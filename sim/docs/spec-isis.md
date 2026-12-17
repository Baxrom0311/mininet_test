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
| `[log.ex]` | `isis/isis_notif_log_support.ex.c` (17 130 bytes) | handle creation and all eight writers read |
| `[pk]` | `isis/isis_pdu.pk.m` (3 387 bytes, binary) | decoded with `strings`/`xxd`: 3 fields |
| `[ici]` | `isis/isis_pkt_rcvd.ic.m` (537 bytes, binary) | decoded: 1 field |
| `[attr]` | `isis/isis.pr.m` (395 121 bytes, binary) | attribute interface decoded with `strings -n 1`/`-n 2` in file order plus targeted `xxd`; symbolic defaults, integer ranges and IEEE-754 big-endian doubles decoded by hand. The file holds **no** statistic interface — see §18.1 |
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
24. Corrections from the implementation (wave 4)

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
outgoing stream associations with `op_topo_assoc_count` and, if the count is not 1, calls
`isis_fatal_error`, which is a thin wrapper over `op_sim_end` — the whole simulation stops.
(`isis_warn_error`, its companion, is a wrapper over `op_prg_odb_print_minor` and so is silent
unless the interactive debugger is on. **VERIFIED** `isis/isis_error.ex.c`, read in full.)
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
codes (which are 15, 16, 17, 18, 20, 24, 25, 26, 27); they are what travels in the packet's `Type`
field and in the modelled header. `[pdu.h]`'s own comment on the enum asserts the opposite — that
the values are from ISO 10589 — and is simply wrong; the values in the file are 0…9. A port should
believe the values, not the comment. **VERIFIED** `[pdu.h]` (the enum body).

### 2.3 Metric limits and metric style `[const.h]` — **VERIFIED**

| name | value | meaning |
|---|---|---|
| `ISISC_METRIC_STYLE_NARROW` | 1 | |
| `ISISC_METRIC_STYLE_WIDE` | 2 | |
| `ISISC_METRIC_STYLE_BOTH` | 3 | |
| `ISISC_MAX_LINK_METRIC_NARROW` | 63 | the largest value that fits a link metric 6 bits wide |
| `ISISC_MAX_PATH_METRIC_NARROW` | 1023 | the largest value that fits a path metric 10 bits wide |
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
| `ISISC_DEFAULT_ID_LEN` | −1 | "compare over the **shorter** of the two ids" — a *prefix* comparison, **not** a whole-id comparison (§3.1) |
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
Comparisons — **VERIFIED** `isis_id_support.ex.c`, read in full, and this is the single easiest
thing to get wrong in a port:

* `isis_id_compare(a, b, len)` compares the two *character strings* with `strncmp` and normalises the
  result to −1 / 0 / +1. `len` is a **modelled** length in bytes and is doubled before use. The
  sentinel `len = ISISC_DEFAULT_ID_LEN` (−1) does **not** mean "the whole id": it means
  `min(strlen(a), strlen(b))`, i.e. compare only as far as the **shorter** id goes. Two ids of
  different length where one is a prefix of the other therefore compare **equal**. That is
  load-bearing, not incidental: it is what lets a 7-byte LAN id in an IS-Neighbours entry find the
  8-byte pseudonode LSP id in the SPF graph (§14.1), and it is why `isis_system_route_table_calc`
  has to build the full local LSP id before looking the root vertex up (§3.3).
* `isis_id_and_id_length_compare(a, b)` compares the **lengths first** (shorter id sorts first) and
  only falls through to a string comparison when the lengths are equal. This, not `isis_id_compare`,
  is what orders the LSP database (§11.1).

Predicates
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
if len(area_id) is ODD: isis_id_set left-pads it with one '0'      # isis_id_support.ex.c:188-198
```

So the shortest legal NET is area (at least 2 hex chars) + system id + `00`, the N-selector must be
exactly `00`, and dots are purely cosmetic. The area id is *everything* in front of the system id —
the model does not require the AFI/IDI structure of a real NSAP. **VERIFIED** `[sys.ex]`.

There is **no parity check** on the area part: `isis_system_net_parse` copies whatever is left into
the area-id string with a plain `strncpy` of that length, and `isis_id_set` — reached through
`isis_id_from_str_create` — prepends a `'0'` to any odd-length id string before storing it. So
`4.0001.0000.0000.0001.00` with `System ID Length` 6 is a NET the model accepts, with area id
`040001` (3 bytes). A port that refuses an odd number of area hex digits loses IS-IS on that node
entirely: no NET is accepted, `isis_sv_init` fails and the node ends in `Stop`. Our `net_parse`
left-pads the area part the same way; `Id::from_hex` itself stays strict, because it is the general
hex parser and this is the only path the model pads. **VERIFIED** `[sys.ex]`, `[id.ex]`.

A single hex digit of area is still rejected, but by the length rule `n >= sys_id_str_len + 4`
rather than by any parity test.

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

### 3.4 Area matching — **VERIFIED** `[intf.ex]`, `[id.h]`, `[id.ex]`

Two systems "share an area" if any area id in one list matches any area id in the other
(`isis_id_area_lists_compare`). The match is a **prefix** test, not an equality test:
`isis_id_area_lists_compare` compares each pair with `isis_id_compare(a, b, ISISC_DEFAULT_ID_LEN)`
(`isis_id_support.ex.c:461`), and that sentinel makes `isis_id_compare` take
`len = min(isis_id_str_len(a), isis_id_str_len(b))` and `strncmp` over exactly that many
characters (`isis_id_support.ex.c:372-375`). So area ids `49` and `49.0001` are the SAME area for
every purpose this test serves: two such routers form a level-1 adjacency and share one level-1
database. Only when the shorter id differs from the longer one inside its own length (`49` vs
`4A.0001`) is there no overlap. That test drives the level-1 adjacency check of §7.3 and the
level-1 database lookup of §11.1.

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

### 4.1 `isis_start_processing` — **VERIFIED** `[root.c]` (read in full)

In this order:

1. Read the parent node's `condition` attribute into a `Boolean`. If the node is failed, **return at
   once**, before step 2.
2. Mark the system active (`IsisT_System::isis_active = OPC_TRUE`).
3. Re-enable failure and recovery interrupts (`op_intrpt_enable` for `OPC_INTRPT_FAIL` and
   `OPC_INTRPT_RECOVER`).
4. Walk the interface table by index and, for every entry that is neither absent nor a loopback,
   invoke the level-1 interface FSM child with `ISISC_INTERFACE_UP_CODE` if it exists and then the
   level-2 one if it exists. There is **no** test here of whether the IP interface is operational or
   connected — that test lives in the children's `Waiting` and `Point-to-Point` enter executives
   (`ip_rte_intf_is_unconnected`, §5.3, §5.5), which is why an unconnected interface still reaches
   `Waiting` or `Point-to-Point` but sends nothing.
5. Replay every interrupt parked in `Wait` through `isis_pending_interrupts_process` — **after** the
   interfaces are up, so a PDU that arrived between the IP notification and the start time is
   delivered to an interface FSM that has already left `Down`. (This resolves what §23 used to list
   as an open point.)

The early return of step 1 is a dead end, not a deferral: because the enable calls of step 3 are
*after* it, a node that is failed at the IS-IS start time keeps failure and recovery interrupts
**disabled** (they were switched off in `Init`, §1.1) and so never receives the recovery interrupt
that would start IS-IS. On that node IS-IS stays silent for the whole run. **VERIFIED** `[root.c]`
(the `Init` enter executive's two `op_intrpt_disable` calls and this function's ordering). Our port
reproduces the silence and writes one configuration-warning log line, because the alternative is to
diverge from the reference run.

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
    isisnl_discard_packet(header, node_name, <reason text: the header check failed>)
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
* leaves `lan_id_ptr` alone — it was already set to `lan_id(system id, circuit id)`, per level,
  by `isis_intf_info_parse` before any FSM ran (§24.3), so a broadcast circuit's IIHs carry the
  circuit's own LAN id from the very first hello and the first election only confirms or replaces
  it;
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
system-id *buffer* (keeping the `IsisT_Id` shell), cancels timers through
`isis_interface_fsm_timers_cancel`, and kills every neighbour of this (interface, level):
`isis_interface_fsm_kill_all_neighbors` removes each neighbour from the list and
`isis_neighbor_destroy`s it, which invokes the child with `ISISC_KILL_NBR_CODE` first.
**VERIFIED** `[intf.c]`, `[nbr.ex]`.

`isis_interface_fsm_timers_cancel` cancels **six** handles, not four: this level's LAN IIH, wait,
CSNP and PSNP handles on the `IsisT_Intf_FSM`, **and** the ISH and point-to-point IIH handles on the
shared parent `IsisT_Interface`. The last two are per-interface, not per-level, so on a level-1-2
point-to-point circuit **either** level going down silences the ISH and IIH chains for **both**.
That is the mechanism, not an accident of ownership: the handles live on `IsisT_Interface`
(**VERIFIED** `[defs.h]`), one `op_pro_invoke`-driven chain serves both levels because a
point-to-point IIH is level-agnostic, and whichever level's child enters `Point-to-Point` or
`Initializing` first starts it while the second finds the handle valid and pending and does nothing.
**VERIFIED** `[intf.c]` (`timers_cancel`), `[intf.c]`/`[nbrf.c]` (both `..._timer_set` guards).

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
   from which of the two `rt_calc_evh` handles is still free. Two quirks of that selection to keep:
   on a dual-stack node, the "both handles free" and the "only the IPv6 handle free" branches both
   assign the resulting event handle to `rt_calc_evh[IPv4]` **and** `rt_calc_evh[IPv6]`, so an
   IPv6-only calculation also occupies the IPv4 slot and blocks the next IPv4 scheduling until it
   fires; and the single-family branches assign only their own slot. **VERIFIED** `[intf.c]`.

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
  * anything else → `isis_interface_fsm_message_received(pdu)`;
* `Waiting`, `DIS`, `DIS-Other` (all three call `isis_interface_fsm_lan_message_process`):
  * any IIH type → `isis_interface_lan_iih_pdu_rcvd` (§7.2);
  * anything else → `isis_interface_fsm_message_received(pdu)`.

`isis_interface_fsm_message_received(pdu)` handles the PDU **itself, at the interface level, with no
neighbour lookup and no adjacency-state check whatsoever** (**VERIFIED** `[intf.c]`, read in full):

```
switch (pdu type):
    L1 CSNP, L2 CSNP, L1 PSNP, L2 PSNP:  isis_ls_snp_pdu_rcvd(intf_fsm, pdu) ; destroy the PDU
    L1 LSP,  L2 LSP:                     isis_ls_lsp_pdu_rcvd(intf_fsm, pdu) ; do NOT destroy it
    anything else:                       destroy the PDU
```

This is the single most important structural fact about the receive path, and it has three
consequences a port must get right:

1. **`ISISC_MESSAGE_RCVD_CODE` is never sent to a neighbour process.** The three call sites of
   `isis_neighbor_process_invoke` outside the neighbour-support file pass only
   `ISISC_IIH_RCVD_CODE`, `ISISC_KILL_NBR_CODE`, `ISISC_LAN_TWO_WAY_CODE` and
   `ISISC_LAN_ONE_WAY_CODE`; `isis_neighbor_create` / `isis_neighbor_destroy` add
   `ISISC_INIT_CODE` and `ISISC_KILL_NBR_CODE`. **VERIFIED** by a directory-wide grep. The
   neighbour FSM's `ISIS_MESSAGE_RCVD` condition, `isis_neighbor_fsm_up_message_received` and the
   logging branch of `isis_neighbor_fsm_initializing_message_process` are therefore all **dead
   code** (§6.2, §6.3).
2. **LSPs, CSNPs and PSNPs are processed without any adjacency.** A router accepts and installs an
   LSP from a system it has never exchanged a hello with, as long as the PDU passes the header check
   (§9.2), the receiving interface is found, and the interface FSM is not in `Down`. On a LAN this
   means database synchronisation can start before the hello protocol has converged. §19.21 records
   it.
3. The only state that gates PDU processing is the **interface** state: `Down` discards with a log
   entry (§5.2); `Waiting`, `Point-to-Point`, `DIS` and `DIS-Other` all process.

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

**`ISIS_MESSAGE_RCVD` is unreachable here.** Nothing ever invokes a neighbour process with
`ISISC_MESSAGE_RCVD_CODE` (§5.7, consequence 1), so in the three rows above where it appears as a
disjunct it can never be the reason the arc is taken. The rows are reproduced as the model declares
them; a port may implement the condition and will find it never fires, or omit it and document why.
**VERIFIED** `[nbrf.c]`, `[intf.c]`, `[intf.ex]`, `[nbr.ex]` (every `isis_neighbor_process_invoke`
call site).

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

The `ISIS_MESSAGE_RCVD` branch — which would discard a non-hello PDU and write a packet-discard log
entry — is **dead** (§5.7, consequence 1): LSPs and SNPs never reach a neighbour process. The live
branch is the one-way LAN IIH, which is dropped **silently** and has **no other effect at all**.

That last point is worth stating plainly, because it is the opposite of what the state name
suggests: **the hold timer is armed only in `Up`.** `isis_neighbor_hold_timer_reset` has exactly one
call site in the whole library, `isis_neighbor_fsm_up_iih_received` (§6.5). **VERIFIED** `[nbrf.c]`,
`[nbr.ex]`, directory-wide grep (three hits: the prototype, the definition and that one call). Two
consequences a port must reproduce:

* A neighbour that **never reaches `Up`** has no hold timer and therefore **never times out**. It
  stays in `Initializing` for the rest of the run unless the interface goes down, the point-to-point
  peer's system id changes (§7.1), or an MT mismatch kills it (§7.4). It is invisible to the DIS
  election (§8.1) and to LSP generation (§13.3), but it *is* listed in every outgoing IIH (§7.2) and
  in the pseudonode LSP (§8.2), so it is observable in PDU sizes.
* A neighbour that falls back from `Up` to `Initializing` on a one-way IIH **keeps the hold timer
  that was armed while it was `Up`** — nothing cancels it on the way out (only `Down` enter does
  that, §6.6). So it dies when that timer expires unless it gets back to `Up` first, and the time it
  has left is measured from the last IIH that listed us, not from the fallback.

The information a one-way IIH carries is absorbed by the interface-level code only when the
neighbour is **created** by it (§7.2); a one-way IIH to an existing neighbour updates nothing — not
the MT support, not the address, not the priority, not the LAN id.

Note the asymmetry a port must keep: on a **point-to-point** circuit the periodic IIH send timer is
*driven from* the neighbour process (`isis_neighbor_fsm_p2p_iih_timer_set` is the callback); on a
**broadcast** circuit from the interface process. The periodic ISH is always driven from the
interface process. A point-to-point circuit therefore sends ISHs from the moment it is up and IIHs
only from the moment a neighbour object exists.

The *state* behind the point-to-point chain, however, lives on the shared `IsisT_Interface`, not on
the neighbour and not on the per-level FSM: both the interval (`p2p_iih_send_interval`) and the
event handle (`p2p_iih_send_timer_handle`) are interface-wide, and the ISH pair is too. So on a
level-1-2 point-to-point circuit there is exactly **one** IIH chain and **one** ISH chain for both
levels — whichever level's child arms it first wins, the other finds the handle valid and pending
and returns — and the interval is `min(L1 Hello Interval, L2 Hello Interval)` (§16.2). The IIH the
chain sends is built from *that* neighbour's level FSM, which is also where the advertised Holding
Time comes from (§9.3). **VERIFIED** `[defs.h]`, `[nbrf.c]`, `[root.c]`.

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

`isis_neighbor_fsm_up_message_received` is **dead code**: it is byte-for-byte the same dispatch as
`isis_interface_fsm_message_received` (§5.7) and nothing ever delivers `ISISC_MESSAGE_RCVD_CODE` to a
neighbour process. **VERIFIED** `[nbrf.c]`, `[intf.c]` and every `isis_neighbor_process_invoke` call
site. The live path for an LSP, CSNP or PSNP is the **interface** FSM's, which runs whether or not
any adjacency is `Up`.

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

`isis_neighbor_hold_timer_reset(nbr, holding_time)` — one call site in the whole library, the `Up`
enter executive's `isis_neighbor_fsm_up_iih_received` (§6.2, §6.5): cancel the old handle if valid,
then — subject to the same simulation-efficiency test as the hello timers, spelled out inline here
rather than through `isis_ls_sim_efficiency_check` —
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

### 6.8 `isis_neighbor_fsm_state_change` — the one notification site — **VERIFIED** `[nbrf.c]`

Every state change of a neighbour runs through this function, and it is the **only** place in the
model that notifies anyone of a neighbour event:

```
prev_nbr_state = nbr_state ;  nbr_state = new_state
if prev_nbr_state != nbr_state:
    if the parent interface is BROADCAST:
        schedule_process(intf_fsm->intf_proc_handle, now, ISISC_NEIGHBOR_CHANGE_CODE)
    if the parent interface is POINT-TO-POINT:
        schedule_process(root, now, ISISC_LS_L1_NBR_CHANGE_CODE or ISISC_LS_L2_NBR_CHANGE_CODE)
```

So the split is by circuit type, not by which transition happened:

* on a **broadcast** circuit a neighbour entering or leaving any state re-runs the **DIS election**
  (and nothing else directly — LSP regeneration then follows from the `Calc DIS → DIS/DIS-Other`
  path of §5.6);
* on a **point-to-point** circuit it directly asks the root process for a new **LSP** at that level
  (codes 8 / 9), which §4.2 damps by 0.1 s and which also schedules a route calculation at +0.5 s.

Because the function is called from the enter executives of `Initializing`, `Up` **and** `Down`, the
notification also fires when the neighbour dies — including from inside `Down`, just before the
process destroys itself. The posted interrupt is delivered later, to a process that may already be
gone in the broadcast case (the interface FSM is still alive, so that is safe) or to the root in the
point-to-point case.

One exception, and it changes the event counts: the **first** entry into `Initializing` notifies
**nobody**. `isis_neighbor_create` already sets `nbr_state = IsisC_Neighbor_State_Initializing`
before it creates the process (§6.7), so when the `Init → Initializing` transition runs
`state_change(Initializing)` the before and after values are equal and the `if` does not fire.
**VERIFIED** `[nbr.ex]` (the initialiser), `[nbrf.c]` (the test). A brand-new neighbour therefore
produces no DIS re-election and no LSP regeneration; the first notification for any neighbour is the
one from entering `Up` (or from a `KILL_NBR` that arrives while it is still `Initializing`).

One real consequence on a LAN: a new adjacency that does **not** change the DIS causes the DIS to
re-enter `DIS` from `Calc DIS`, which regenerates the **pseudonode** LSP and schedules a route
calculation, but a DIS-Other router regenerates **nothing** — not even its own LSP, whose
IS-Neighbours entry already names the (unchanged) pseudonode. That is correct, and it is why the
pseudonode LSP is the only thing that has to change when LAN membership changes.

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
family, identified by that neighbour's system id with a zero circuit byte appended. The metric,
address and interface index of an IIH's neighbour entries are deliberately not filled in — which in
practice means the metric is `ISISC_INVALID_METRIC` (2³² − 1, the value
`isis_system_neighbor_create` initialises it to) and the address and interface index are whatever the
pooled allocator last left there. Nothing reads them on the receive side, which only looks at
`nbr_id_ptr` (§7.2), so the values do not matter — but a port must not *rely* on their being zero
either. **VERIFIED** `[intf.ex]` (`isis_interface_iih_nbr_list_get`), `[sys.ex]`
(`isis_system_neighbor_create`).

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

Every one of these paths ends in `isis_neighbor_fsm_state_change`, so every one of them notifies
either the interface FSM (broadcast: re-elect) or the root process (point-to-point: regenerate the
LSP), per §6.8. **VERIFIED** `[nbrf.c]`.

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
  shorter of the two ids, which for two system ids of the configured length is the whole id — a
  byte-wise comparison of the upper-case hex strings). There is no SNPA/MAC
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

### 8.2 Pseudonode LSP — `isis_ls_psn_lsp_generate` — **VERIFIED** `[ls.ex]` (read in full)

Called from exactly one place: the `DIS` enter executive, and only when the FSM has just arrived from
`Calc DIS` (§5.6). **VERIFIED** `[intf.c]`.

```
if intf_fsm->intf_state != IsisC_Intf_State_DIS or the interface is not broadcast:   return
level      = the FSM's level ;  circuit_id = intf_index + 1
lsp_id     = lsp_id(local system id, pseudonode = circuit_id, lsp_number = 0)
if local system id != intf_fsm->dis_sysid_ptr:
    # we are not (or no longer) the DIS: remove and destroy OUR pseudonode LSP locally
    # (unreachable in practice, because the enter executive sets intf_state = DIS first
    #  and the DIS system id is ours whenever it does)
    lookup(lsp_id) with remove = true ; destroy it ; destroy lsp_id ; return
lsp          = create(L1_LSP or L2_LSP, system_id_len, max_area_addrs)
lsp->lsp_id  = lsp_id
lsp->seq     = level_control->next_psn_seq_num++          # a counter of its own
lsp->bits    = LEVEL_1 and/or LEVEL_2 from the system type    # note: NO DEFAULT_METRIC bit
mt           = the interface's address-family support
for each neighbour n on this (interface, level), in list order:     # NO state check at all
    mt |= n->nbr_ip_ver_support
    if n supports IPv4: append an IS-Neighbours entry
        { nbr_id = n->system_id with a zero byte appended, metric = 0,
          nbr_addr = n->nbr_address, intf_index NOT set (pooled memory, see §7.2) }
    if n supports IPv6: the same into the IS IPv6 Neighbours list, with the link-local address
if mt covers IPv4:
    insert at the HEAD of the IPv4 list an entry for the DIS itself
        { nbr_id = local system id with a zero byte appended, metric = 0,
          nbr_addr = the interface's own address, intf_index = ISISC_INTF_INDEX_INVALID (-1) }
    set that list into the IS-Neighbours TLV
if mt covers IPv6: the same for the IPv6 list
lsp->ip_support = mt
append the MT TLV, then the IS-Neighbours TLV (if IPv4), then the IS IPv6 Neighbours TLV (if IPv6)
install it; set SRM on every interface of this level; destroy the LSP it displaced; flood it
```

Five facts that matter:

1. **Every entry's metric is 0** — the link cost is charged once, on the router→pseudonode edge of
   the routers' own LSPs (§13.3). T-13 of §22 is the regression guard.
2. The DIS **lists itself**, at the head of the list, with interface index −1.
3. The loop has **no `nbr_state == Up` check**, so a neighbour in `Initializing` is already in the
   pseudonode LSP. It produces no SPF edge until that system's own LSP arrives (the vertex lookup
   fails, §14.1), so it is harmless, but it does change the LSP's size.
4. The pseudonode LSP carries **only** the MT and IS-Neighbours TLVs: no Area Addresses, no IP
   reachability, no TE Router ID, and the `DEFAULT_METRIC` bit of §2.4 is **not** set (unlike a
   router's own LSP). A level-1-only router looking for the nearest attached level-2 router (§14.2)
   therefore never mistakes a pseudonode for one, which is what the `DEFAULT_METRIC` test is doing
   there.
5. `next_psn_seq_num` is per level and independent of `next_lsp_seq_num`, so the first pseudonode
   LSP a router ever generates also carries sequence number **0** (§11.3).

There is **no** mechanism to purge a pseudonode LSP out of the *network* when a router stops being
DIS. The "not the DIS" branch above removes it from the local database only, and is itself
unreachable; nothing ever floods a zero-sequence or zero-lifetime copy. The stale pseudonode LSP
therefore stays in every other router's database until that router becomes DIS again and overwrites
it with a higher sequence number. **VERIFIED** `[ls.ex]`, and by absence across the directory.
§19.5 and T-14 cover the consequence.

---

## 9. PDU formats, field by field, and TLVs

### 9.1 The wire packet — format `isis_pdu` — **VERIFIED** `[pk]`, `[intf.ex]`

The OPNET packet format has exactly **three** fields:

| field | type | size | contents |
|---|---|---|---|
| `Type` | integer | **0 bits** (explicitly does not contribute to the packet size) | the `IsisT_PDU_Type` value, for convenience of inspection |
| `Header` | structure | **64 bits**, fixed | the common IS-IS PDU header |
| `PDU Fields` | structure | **set per packet** to `pdu->pdu_len` bytes | the whole `IsisT_PDU` (type-specific header + TLV list) |

`isis_interface_pdu_send` builds the packet with `op_pk_create_fmt("isis_pdu")`, installs the
`IsisT_PDU` in `PDU Fields` with a copy procedure (`isis_pdu_copy`), a destroy procedure
(`isis_pdu_destroy`) and the size `pdu->pdu_len` **bytes**, writes `Type`, and then sets the
packet's **bulk size** to

```
bulk_size_bits = pdu_len * 8 - ISISC_PDU_HEADER_LEN        # = pdu_len*8 - 64
```

so that the fixed 64-bit `Header` field plus the bulk makes the total exactly `pdu_len * 8` bits —
*provided* the `PDU Fields` structure itself contributes nothing to the total. It is the one open
question about the size, and §24.8 works the arithmetic out for each of the three coherent
readings. **VERIFIED** `[intf.ex]`.

If the parent interface's coarse state is not `Up`, `isis_interface_pdu_send` destroys the PDU and
sends nothing. **VERIFIED** `[intf.ex]`.

### 9.2 Common header — `IsisT_PDU_Header` — **VERIFIED** `[pdu.h]`, `[pk]`, `[pdu.ex]`

The structure the model actually carries has four meaningful fields; the packet format's 64-bit
`Header` accounts for four further bytes that are modelled only as size:

| field | bits | modelled? | semantics |
|---|---|---|---|
| `header_len` | 8 | yes | length in bytes of the common + type-specific header |
| `id_length` | 8 | yes | the sender's system-id length in bytes |
| `pdu_type` | 8 | yes | `IsisT_PDU_Type` |
| `max_area_addrs` | 8 | yes | the sender's `Maximum Area Addresses` |
| protocol id | 8 | size only | — |
| version / protocol-id extension | 8 | size only | — |
| version (2) | 8 | size only | — |
| reserved | 8 | size only | — |

There is **no checksum field**, no PDU-length field on the wire and no "R" bits.

`header_len` is computed at PDU creation from the type and the system-id length `L` (**VERIFIED**
`[pdu.ex]` `isis_pdu_header_create`):

| PDU type | `header_len` (bytes) |
|---|---|
| L1 / L2 LAN IIH | `15 + L + L` (source id and LAN id) |
| P2P IIH | `14 + L` (source id) |
| P2P ISH | `10 + L − 8` (source id, minus the 8 bytes the packet format adds as `Header`) |
| L1 / L2 LSP | `21 + L` (LSP id) |
| L1 / L2 CSNP | `15 + L + L + L` (source id, start LSP id, end LSP id) |
| L1 / L2 PSNP | **`21 + L`** — the code uses the LSP constant, not `ISISC_PDU_PSNP_HEADER_LEN` |

The PSNP row is a model defect worth reproducing deliberately or fixing deliberately: the constant
`ISISC_PDU_PSNP_HEADER_LEN` (11) is declared in `[pdu.h]` and never used, and PSNPs are therefore
**10 bytes larger** than their declared header length. Our port keeps OPNET's arithmetic so PDU
sizes match a reference capture; §19.9 and T-17 record it. **VERIFIED** `[pdu.ex]`, `[pdu.h]`.

The ISH row subtracts `ISISC_PDU_HEADER_LEN/8` = 8 so that the total still comes out right, because
the packet format adds its own fixed 8-byte `Header` on top of `pdu_len`. With the default
`L = 6` this makes an ISH's `pdu_len` 8 bytes and the packet 64 bits — i.e. an ISH is exactly the
format's header and nothing else. **VERIFIED** `[pdu.ex]`, `[intf.ex]`.

`pdu_len` starts at `header_len` and grows by `tlv.len + 2` for every TLV appended
(`isis_pdu_tlv_set` inserts at the **tail** of the TLV list). **VERIFIED** `[pdu.ex]`.

`isis_pdu_header_check(system, header)` — run on every received PDU before anything else
(**VERIFIED** `[pdu.ex]`):

```
id_len = header->id_length ;  if id_len == 0: id_len = 6
if id_len != system->system_id_len:                                   reject
max_aa = header->max_area_addrs ;  if max_aa == 0: max_aa = 3
if the PDU type is NOT one of {P2P ISH, L2 LAN IIH, L2 LSP, L2 CSNP, L2 PSNP}:
    if max_aa != system->max_area_addrs:                              reject
accept
```

So level-2 PDUs and ISHs skip the max-area-addresses check, zero means "6" for the id length and
"3" for max-area-addresses, and a mismatch in either produces the `Packet_Discards` log entry of
§20.

### 9.3 Type-specific headers — **VERIFIED** `[pdu.h]`, `[intf.ex]`, `[ls.ex]`

**LAN IIH** (`IsisT_LAN_IIH_PDU`), level 1 or 2:

| field | size | set from |
|---|---|---|
| Source ID | `L` bytes | the local system id |
| Circuit Type | (within the 15 fixed bytes) | the interface's `IsisT_Circuit_Type` |
| Holding Time | " | `(int)(lan_iih_send_interval × hello_multiplier)` |
| Priority | " | the FSM's `priority` for this level |
| LAN ID | `L` bytes | the FSM's current `lan_id_ptr` |

With the defaults a **non-DIS** router advertises Holding Time 10 × 3 = **30 s**, and a **DIS**,
whose `lan_iih_send_interval` has become 10/3, advertises (10/3) × 3 = **10 s**. The value is
truncated to `int`. **VERIFIED** `[intf.ex]`, `[intf.c]`, `[pdu.ex]`.

**P2P IIH** (`IsisT_P2P_IIH_PDU`):

| field | size | set from |
|---|---|---|
| Source ID | `L` bytes | the local system id |
| Circuit Type | (within the 14 fixed bytes) | the interface's circuit type |
| Holding Time | " | `(int)(lan_iih_send_interval × hello_multiplier)` — note the *LAN* interval variable, even for a point-to-point IIH, and note that it is a different variable from the one the point-to-point send chain uses |
| Circuit ID | 1 byte | `interface index + 1` |

**P2P ISH** (`IsisT_P2P_ISH_PDU`): Source ID only, and `max_area_addrs` is passed to
`isis_pdu_create` as **0**, not as the system's value — which the header check then reads back as 3
(§9.2), and which does not matter because an ISH skips that check anyway. **VERIFIED** `[intf.ex]`.

On a point-to-point circuit the advertised Holding Time and the actual IIH period are computed from
**two different variables** and can disagree. The period is `IsisT_Interface::p2p_iih_send_interval`,
which on a level-1-2 circuit is `min(L1 Hello Interval, L2 Hello Interval)`; the advertised Holding
Time is that level FSM's `lan_iih_send_interval × hello_multiplier`, and `lan_iih_send_interval` is
set per level from that level's own `Hello Interval` and is never divided on a point-to-point circuit
(the ÷ multiplier only happens on entering `DIS`, §5.6). Configure the two levels' hello intervals
differently on one point-to-point circuit and the IIHs go out at the shorter interval while
advertising a holding time derived from whichever level's neighbour process owns the chain.
**VERIFIED** `[root.c]`, `[defs.h]`, `[intf.ex]`.

**LSP** (`IsisT_LS_PDU`):

| field | size | set from |
|---|---|---|
| LSP ID | `L + 2` bytes (the 21 fixed bytes assume a zero-length id, and `+L` is added once) | system id ‖ pseudonode number ‖ LSP number |
| Remaining Lifetime | (within the fixed bytes) | **always 0** — never computed (§ fact 3) |
| Sequence Number | " | `level_control->next_lsp_seq_num++` (or `next_psn_seq_num++` for a pseudonode LSP) |
| LSP bit fields | " | §2.4 |

Two fields of `IsisT_LS_PDU` are **local state, not wire content**: `flag_array[SRM]` and
`flag_array[SSN]` are per-interface bit arrays (`unsigned long*`, sized to the interface count so
that nodes with more than 32 interfaces work), and `ip_support` caches what the LSP's MT TLV says.
**VERIFIED** `[pdu.h]`, `[ls.ex]`.

**CSNP** (`IsisT_CSN_PDU`): Source ID (`L`), Start LSP ID (`L`), End LSP ID (`L`). The source id is
the local system id; the model notes it should carry a zero circuit id. Start and End are copied
from the **first** and **last** entry of the LSP-entries list the CSNP carries, i.e. they describe
the range actually present rather than the full `0…FF` span. **VERIFIED** `[ls.ex]`
(`isis_ls_snp_pdu_send`).

**PSNP** (`IsisT_PSN_PDU`): Source ID (`L`) only.

### 9.4 TLVs — **VERIFIED** `[tlv.h]`, `[tlv.ex]`

A TLV is `IsisT_TLV { IsisT_TLV_Type type; int len; void* value; }` where `len` is the modelled
length of the **value** only; the two bytes of type and length are added by `isis_pdu_tlv_set`.

The `type` is the model's own enum index, **not** the ISO/RFC TLV code. I searched the whole
directory for the real code numbers (1, 2, 128, 129, 130, 132, 134, 135, 222, 229, 232, 235, 236,
237) and found none; the print procedures do not print them either, despite a comment claiming they
do. A port that wants to interoperate with real IS-IS must choose the standard codes itself; a port
that only has to match OPNET can keep the enum. **VERIFIED** `[tlv.h]`, `[tlv.ex]`, directory grep.

| enum value | model name | standard code (**UNVERIFIED**, standards knowledge) | value payload |
|---|---|---|---|
| 0 | `IsisC_TLV_Type_Area_Addresses` | 1 | list of `IsisT_Id` (area ids) |
| 1 | `IsisC_TLV_Type_IS_Neighbors` | 2 (LSP) / 6 (IIH) | list of `IsisT_System_Neighbor` |
| 2 | `IsisC_TLV_Type_IP_Int_Reachability` | 128 | list of `IsisT_IP_Int_Reach_Info` |
| 3 | `IsisC_TLV_Type_IP_Ext_Reachability` | 130 | list of `IsisT_Inet_Ext_Reach_Info` |
| 4 | `IsisC_TLV_Type_IP_Intf_Addresses` | 132 | list of `IpT_Address` |
| 5 | `IsisC_TLV_Type_LSP_Entries` | 9 | list of `IsisT_LSP_Entry` |
| 6 | `IsisC_TLV_Type_TE_RID` | 134 | one `IpT_Address` (the TE router id) |
| 7 | `IsisC_TLV_Type_IIH_MT` | 229 | one `IsisT_MT_Info` |
| 8 | `IsisC_TLV_Type_LSP_MT` | 229 | one `IsisT_MT_Info` |
| 9 | `IsisC_TLV_Type_IS_IPv6_Neighbors` | 222 | list of `IsisT_System_IPv6_Neighbor` |
| 10 | `IsisC_TLV_Type_Ext_Reachable_IPv6` | 236 | list of `IsisT_IPv6_Reach_Info` |
| 11 | `IsisC_TLV_Type_Int_Reachable_IPv6` | 236 | list of `IsisT_IPv6_Reach_Info` |
| 12 | `IsisC_TLV_Type_IIH_IPv6_Intf_Addresses` | 232 | one `InetT_Address` |

Modelled value lengths, in bytes — these are the numbers that decide packet sizes, so they are the
part a port must copy exactly (**VERIFIED** `[tlv.ex]`, every `*_value_set`):

| TLV | `len` |
|---|---|
| Area Addresses | Σ over area ids of (`id_len` + 1) |
| IS Neighbors (IPv4) | `1 + Σ (nbr_id_len + 5)`, or `+ 55` instead of `+ 5` for an entry that carries a TE sub-TLV, **+ 2** for the MT id |
| IS IPv6 Neighbors | same formula as above |
| IP Internal Reachability | `Σ (4 + mask_length_in_bits/8)` **+ 2** for the MT id |
| IPv4 Reachability (extended form) | `7 × entries` **+ 2** — **dead code**: `isis_tlv_ipv4_reach_value_set` is declared in `[tlv.h]` and defined in `[tlv.ex]` but is **not** in `IsisI_TLV_Value_Set_Proc_Table` and is called from nowhere in the standard library. A port should not implement it. **VERIFIED** `[tlv.ex]` (the table) plus a directory-wide grep (3 hits: the prototype, the definition and its own `FIN`) |
| IP External Reachability | **UNVERIFIED / defective.** The dispatch table routes this TLV to `isis_tlv_ip_int_reach_value_set`, i.e. the IP-*internal* setter, which casts each entry to `IsisT_IP_Int_Reach_Info*` and reads `->subnet_mask`. But §13.4 fills the list with `IsisT_Inet_Ext_Reach_Info` (= `IsisT_IPv6_Reach_Info`), whose layout at that offset is the `addr_ptr`/`up_bit` tail, **not** a subnet mask (`[defs.h]`'s "must be kept aligned" comment covers only the first five fields of the *neighbour* structures, and these two are not layout-compatible here). The resulting length is read out of unrelated memory, so it is not well defined and is not something a port should reproduce. Our port computes `Σ (4 + prefix_length/8) + 2` — the formula the setter was written for — and T-27 records that the OPNET number has to be measured, not predicted. **VERIFIED** `[tlv.ex]` (the dispatch table), `[ls.ex]` (the list's element type), `[defs.h]` (both structures) |
| IP Interface Addresses | `4 × number_of_addresses` |
| LSP Entries | `Σ (8 + lsp_id_len)` |
| TE Router ID | `sizeof(IpT_Address)` (4) |
| MT (IIH or LSP) | 2 for IPv4-only, 2 for IPv6-only, 4 for both, 0 for no-IP |
| IS IPv6 Reachability / Internal Reachable IPv6 | `1 + Σ (6 + prefix_length)` |
| IIH IPv6 Interface Addresses | 18 (16-byte address + 2-byte MT id) |

The `1 +` in the IS-Neighbours and IPv6-reachability formulas is the virtual-link flag byte, which
the model accounts for in the size but never uses.

### 9.5 TLVs per PDU type, in the order the model appends them

**LAN or P2P IIH** — **VERIFIED** `[intf.ex]` (`isis_interface_iih_pdu_send`):

1. MT (`IsisC_TLV_Type_IIH_MT`) — the interface's address-family support; `mt_attach_status` is
   always `IsisC_No_IP`;
2. IIH IPv6 Interface Addresses — only if the interface supports IPv6; carries the interface's
   link-local address;
3. Area Addresses — the system's full area list;
4. IS Neighbors (IPv4) **and** IS IPv6 Neighbors — **only on a broadcast interface**, both always
   present there, each built from the neighbours whose family support matches (§7.2);
5. IP Interface Addresses — only if the interface supports IPv4; exactly **one** address, the
   interface's primary address.

So a point-to-point IIH carries **no neighbour TLV at all**, which is why the two-way check (§7.2)
is a LAN-only mechanism and why a point-to-point adjacency is raised by the ISH/IIH sequence instead.

**LSP** — **VERIFIED** `[ls.ex]` (`isis_ls_lsp_generate`), appended in this order:

1. MT (`IsisC_TLV_Type_LSP_MT`) — the node's address-family support;
2. Area Addresses;
3. if the node supports IPv4: IS Neighbors, IP Internal Reachability, IP Interface Addresses, and —
   only in a level-2 LSP when at least one external route exists — IP External Reachability;
4. if the node supports IPv6: IS IPv6 Neighbors, Internal Reachable IPv6, and — only in a level-2
   LSP with external IPv6 routes — Ext Reachable IPv6;
5. TE Router ID.

**Pseudonode LSP** — **VERIFIED** `[ls.ex]` (`isis_ls_psn_lsp_generate`): the MT TLV, then the
IS-Neighbours TLV if the LAN carries IPv4, then the IS IPv6 Neighbours TLV if it carries IPv6. That
is all — see §8.2.

**CSNP / PSNP** — **VERIFIED** `[ls.ex]` (`isis_ls_snp_pdu_send`): exactly one LSP Entries TLV. If
the entry list would be empty, **no PDU is sent at all**.

### 9.6 `IsisT_LSP_Entry` — **VERIFIED** `[pdu.h]`, `[tlv.ex]`

```
IsisT_LSP_Entry { IsisT_Id* lsp_id_ptr; unsigned int remaining_life; unsigned int sequence_num; }
```

modelled at `8 + lsp_id_len` bytes (2 for lifetime + 4 for sequence + 2 for the checksum the model
does not carry, by arithmetic). `remaining_life` is always 0. The header comment requires this
structure to stay field-compatible with the first three fields of `IsisT_LS_PDU`, because
`isis_system_lsp_hdr_compare` casts an `IsisT_LS_PDU*` to an `IsisT_LSP_Entry*`. A C++23 port should
express the comparison on a small `LspHeader` view instead of relying on layout.

---

## 10. ICIs and inter-process signalling

### 10.1 `isis_pkt_rcvd` — **VERIFIED** `[ici]`

The only ICI format IS-IS owns. One field:

| field | type |
|---|---|
| `interface_rcvd` | integer |

It is **not used** on the receive path, which reads `interface_received` out of IP's own ICI instead
(§4.5). I found no `op_ici_create("isis_pkt_rcvd")` anywhere in the directory. A port does not need
it; we register the format for fidelity and leave it unused. **VERIFIED** `[ici]`, directory grep.

### 10.2 Outbound: `ip_encap_req_v4` — **VERIFIED** `[intf.ex]` (`isis_send_over_ip`)

One **statically cached** ICI is created on first use and reused for every PDU the node ever sends.
Fields set before each send:

| field | value |
|---|---|
| `dest_addr` | `ip_address_node_broadcast_create(interface address, interface mask)` — the directed broadcast of the outgoing interface's subnet |
| `out_intf_index` | the interface index, so IP bypasses its route lookup |
| `src_addr` | the interface's own IPv4 address |

Then `op_ici_install(ici)`, `op_pk_send_forced(pk, system->ip_outstrm)`, `op_ici_install(nil)`.
Two consequences for a port:

* IS-IS sends with a **forced** send, i.e. the IP layer runs nested inside the IS-IS event. Our
  engine supports `op_pk_send_forced` within a partition.
* Because the ICI is reused and the send is forced, the receiving side must have consumed the ICI's
  contents before IS-IS returns — which is exactly what the forced send guarantees.
* On an **IPv6-only** interface this code still builds an IPv4 directed broadcast from
  `intf_ptr->ip_address`, which `isis_intf_info_parse` never assigned for such an interface
  (**VERIFIED** `[root.c]`: only the IPv4 and both-families branches set `ip_address`). §19.17
  records it; our port refuses an IPv6-only IS-IS interface with a configuration error rather than
  reproducing undefined behaviour.

### 10.3 Inbound: IP's indication ICI — **VERIFIED** `[root.c]`

The root process reads three fields from the ICI that accompanies a received packet: `src_addr` and
`dest_addr` (both dynamically allocated `InetT_Address*` which IS-IS **frees**), and
`interface_received` (an `InetT_Address*`, the address of the receiving interface, also freed by
IS-IS). Our `ip` module's indication ICI must expose an equivalent of `interface_received`; today it
offers the interface index, which is strictly better — §21 explains how we bridge the two.

### 10.4 Redistribution ICI — **VERIFIED** `[root.c]` (`isis_ext_route_info_process`)

The `EXT_ROUTE` process interrupt carries an ICI with a single pointer field `redist info` to an
`IpT_Redist_Ici_Info`, which holds the IP common-route-table entry and a redistribution type. IS-IS
reads it, converts it and destroys both the ICI and the info structure. §15.3 has the algorithm.

### 10.5 Process invocation payloads — **VERIFIED** `[defs.h]`, `[lvl.h]`

| direction | payload |
|---|---|
| root → interface child, code `ISISC_INIT_CODE` | the `IsisT_Intf_FSM*` itself |
| root → interface child, code `ISISC_MESSAGE_RCVD_CODE` | `IsisT_Level_Packet_Data { IsisT_PDU* pdu_ptr; IsisT_Interface* rcvd_intf_ptr; }` |
| root → interface child, codes 20 / 21 | none needed |
| interface → neighbour child, code `ISISC_INIT_CODE` | the `IsisT_Neighbor*` itself |
| interface → neighbour child, codes 3 / 30 / 31 / 32 | the `IsisT_PDU*` (ownership transfers) |
| interface → neighbour child, code 34 | none |

all wrapped in `IsisT_Invoke_Info { int code; void* data; }`. `IsisT_Level_Fail_Rec_Data`
(`{ Objid failrec_objid; void* object_ptr; unsigned char status; }`) is declared in `[lvl.h]` for the
level-control process that does not exist; I found no use of it. **VERIFIED** `[lvl.h]`, grep.

---

## 11. The LSP database

### 11.1 Structure — **VERIFIED** `[defs.h]`, `[sys.ex]`

```
IsisT_LSP_Database      { List* area_lsp_dbase_lptr; }        # one process-wide singleton
IsisT_Area_LSP_Dbase    { IsisT_Level level;
                          List* area_addr_lptr;               # the area ids this DB belongs to
                          List* lsp_lptr;                     # IsisT_PDU, sorted by (id length, LSP id)
                          PrgT_Graph* area_graph_ptr[2];      # per topology (IPv4, IPv6)
                          unsigned char dirty_flag[2];
                          PrgT_Graph* te_graph_ptr;    unsigned char te_dirty_flag;
                          PrgT_Graph* delay_graph_ptr; unsigned char delay_dirty_flag;
                          double last_update_time[2]; }
```

The database is keyed by **(level, area address set)**, so one node can hold several area databases
at level 1 (one per area it has an address in) and the level-2 database is a separate entry. The
handle is obtained with `isis_system_lsp_dbase_get()`, which returns a **process-wide singleton** —
in OPNET all IS-IS systems in the simulation share one top-level list and each node's entries are
found by (level, area). A port should give each node its own database and index by level only, with
the area list as a filter, which is behaviourally identical and avoids the shared global; §21 notes
it as a deliberate structural change.

`lsp_lptr` is kept sorted by `isis_system_lsp_compare`, which is `isis_id_and_id_length_compare`
over the LSP ids — so the order is **id length first, then the hex string** (§3.1). With a fixed
system-id length every LSP id is the same length and this degenerates to plain lexicographic order,
which is what makes the merge
walk of §12.4 and the CSNP range of §9.3 well defined. **VERIFIED** `[sys.ex]`.

### 11.2 Lookup, insert, install — **VERIFIED** `[sys.ex]`

* `isis_system_area_lsp_dbase_lookup(db, level, area_addr_lptr)` returns the list of area databases
  matching the level and sharing an area address.
* `isis_system_lsp_lookup(db, level, areas, lsp_id, remove?)` walks every matching area database and
  every LSP in it, skipping PDUs that are not L1/L2 LSPs, and compares the LSP ids with
  `isis_id_compare(..., ISISC_DEFAULT_ID_LEN)` — a **prefix** comparison over the shorter of the two
  ids (§3.1), *not* a full-id comparison, so a lookup by a short id matches any longer id that
  starts with it. On a hit it
  marks the area database **dirty** (so the SPF graph is rebuilt) and optionally removes the LSP.
  Note the dirty flag is set on a *lookup*, not only on a change — a conservative over-invalidation
  our port can keep or tighten; tightening it changes no result, only run time.
* `isis_system_lsp_install(system, level, num_interfaces, areas, new_lsp)` inserts the new LSP in id
  order, allocates its SRM/SSN bit arrays for `num_interfaces` interfaces, removes and **returns**
  any previous LSP with the same id (the caller destroys it), sets `dirty_flag` and
  `last_update_time` for every topology the LSP's `ip_support` covers, and — if the new LSP's
  sequence number is greater than 0 — fires an OMS convergence trigger with an undefined time.
  **VERIFIED** `[sys.ex]` (the dirty-flag/convergence tail read in full; the insert and SRM
  allocation scanned).
* `isis_system_area_lsp_all_get(db, level, areas)` returns a fresh list of every LSP at that level
  in the matching areas — used by the retransmission walk.

### 11.3 Sequence numbers — **VERIFIED** `[defs.h]`, `[ls.ex]`

Each `IsisT_Level_Control` holds `next_lsp_seq_num` and `next_psn_seq_num`, both `unsigned int`.
They start at **0** (the structure is zero-initialised by `op_prg_mem_alloc`), so the **first LSP a
router generates carries sequence number 0** and the counter becomes 1. That matters, because
sequence number 0 is also the model's marker for "I know this LSP exists but have not got it yet"
(§12.4): an LSP with sequence number 0 is **excluded from the SPF graph** (§14.1). Our port starts
both counters at 1 so that a real first LSP is never confused with a placeholder; §23 records the
difference and T-18 measures it.

There is no sequence-number wrap handling, no `MaxAge`-style exhaustion and no 32-bit wrap test
anywhere. **VERIFIED** by absence.

### 11.4 Lifetime, purge and refresh — **VERIFIED** (fact 3 of the preamble)

None of the three exists:

* `remaining_life` is always 0 and never read;
* nothing schedules a periodic self-LSP refresh — a router regenerates its LSP only when §4.2 is
  triggered by a topology change;
* nothing purges an LSP, by zero lifetime or otherwise. An LSP whose originator disappears stays in
  every database for the rest of the simulation.

The practical consequence is that a failed router's LSP keeps describing its links; what removes it
from the *topology* is the **neighbours'** regenerated LSPs no longer listing it, because the SPF
graph only creates an edge when both endpoints' LSPs exist and the edge is anchored at the
advertising vertex (§14.2). This is a real and visible difference from ISO 10589 and it changes
convergence after a node failure; §19.2 and T-19 cover it.

---

## 12. Flooding, SRM/SSN and CSNP/PSNP synchronisation

### 12.1 The flags — **VERIFIED** `[pdu.h]`, `[ls.ex]`

Each LSP in the database carries two per-interface bit arrays:

* **SRM** (`IsisC_LSP_SRM_Flag`) — "send this LSP out of that interface";
* **SSN** (`IsisC_LSP_SSN_Flag`) — "acknowledge this LSP on that interface with a PSNP".

Operations: `isis_pdu_lsp_flag_set/clear/get(pdu, flag, intf_index)`,
`..._set_all/clear_all(pdu, flag, num_intfs)` and
`..._set_all_in_level/clear_all_in_level(pdu, flag, level, system)`, the last pair restricted to the
interfaces that have an FSM at that level. The arrays are `unsigned long*` sized from the interface
count, so nodes with more than 32 interfaces work.

### 12.2 `isis_ls_flood(system, lsp)` — **VERIFIED** `[ls.ex]`

```
level = the LSP's level
for intf_index in 0 .. num_interfaces-1:
    if not SRM(lsp, intf_index):            continue
    intf = interface_table[intf_index]
    if intf has no FSM at `level`:           continue
    if intf->intf_fsm_ptr[level]->num_up_neighbors == 0:   continue
    send a COPY of the LSP out of intf
    if intf is broadcast:
        clear SRM(lsp, intf_index)
```

The asymmetry is deliberate and is the whole retransmission design: on a **broadcast** circuit the
SRM flag is cleared as soon as the LSP has been sent once (flooding on a LAN is not acknowledged
per-neighbour, the DIS's periodic CSNP repairs losses); on a **point-to-point** circuit SRM stays
set, so the PSNP timer's retransmission walk (§12.5) keeps resending the LSP every
⌈`Retransmit Interval`⌉ seconds until a PSNP or CSNP clears the flag.

A port must also note what flooding does **not** do: it does not skip the interface the LSP arrived
on (the caller clears that SRM bit first, §12.3), it does not rate-limit (`LSP Interval` /
`Retransmit Throttle Interval`, both 33 ms, are never read), and it does not respect mesh groups.

### 12.3 Receiving an LSP — `isis_ls_lsp_pdu_rcvd` — **VERIFIED** `[ls.ex]`

```
level   = the LSP's level
rcvd_ix = the receiving interface index
existing = lsp_lookup(db, level, areas, lsp->lsp_id)

# --- case A: the LSP claims to come from us ---
if compare(system_id, lsp->lsp_id, system_id_len) == 0:
    if existing == nil:
        major diagnostic (we hold no copy of our own LSP); destroy the received LSP; return
    if lsp->seq > existing->seq:
        existing->seq = next_lsp_seq_num = lsp->seq + 1
        set SRM on every interface of this level for `existing`
        flood(existing)
        destroy the received LSP; return
    # else fall through to the normal path

# --- case B: is the received LSP newer? ---
need_install = (existing == nil) or (lsp->seq > existing->seq)
if need_install:
    old = lsp_install(system, level, num_interfaces, areas, lsp)
    if old != nil: destroy old
    schedule a route calculation at now + 0.5 for the address families that both
        the LSP's ip_support and our own support, reusing a pending event where one exists
        (code 1 for both, 40 for IPv4 only, 41 for IPv6 only)

# --- case C: flags ---
if existing == nil or lsp->seq > existing->seq:          # note: `existing` was REASSIGNED above
    set SRM on every interface of this level for the received LSP
    clear SRM on the receiving interface
    if the receiving circuit is point-to-point:
        clear SSN on every interface of this level
        set   SSN on the receiving interface
        intf_fsm->psnp_required = true
    flood(the received LSP)
else:
    if lsp->seq == existing->seq:
        clear SRM on the receiving interface for `existing`
        set   SSN on the receiving interface for `existing`
        intf_fsm->psnp_required = true
    else:                       # lsp->seq < existing->seq: ours is newer
        set   SRM on the receiving interface for `existing`
        clear SSN on the receiving interface for `existing`
    destroy the received LSP
```

Three things to flag for the port:

* The self-LSP case (A) is the **sequence-number recovery** mechanism: a router that sees a higher
  sequence number for its own LSP jumps its counter to that value + 1 and re-floods. It does not
  regenerate the content, only renumbers the stored copy.
* "Comes from us" is tested as `isis_id_compare(system_id, lsp_id, system_id_len) == 0`, a prefix
  comparison over the system-id length only (§3.1), so case A also catches a router's own
  **pseudonode** LSPs — their ids start with the same system id. When it does, the counter it jumps
  is `level_control->next_lsp_seq_num`, the counter for the router's *own* LSP, **not**
  `next_psn_seq_num` (§11.3). A port that keeps the two counters separate, as OPNET does, inherits
  this: a returning copy of our pseudonode LSP with a higher sequence number pushes the router-LSP
  counter forward, and the next router LSP jumps its sequence number accordingly. **VERIFIED**
  `[ls.ex]`, `[defs.h]`, and §3.1's comparison semantics.
* In case C the variable `existing` has been **reassigned** by the install in case B to the *old*
  LSP that `lsp_install` returned (which is `nil` for a brand-new LSP). So after a successful
  install of a brand-new LSP the first branch is taken because `existing == nil`; after a successful
  install of an *updated* LSP, `existing` is the old PDU, `existing_seq` is the old sequence number,
  and `lsp->seq > existing_seq` still holds — so the first branch is taken in both cases, which is
  what we want. But when `need_install` was false, `existing_seq` was assigned in case B and the
  comparison is well defined. The only path that reads an uninitialised `existing_seq` would be
  `existing == nil` with `need_install` true, where the `||` short-circuits. Our port should
  restructure this into an explicit three-way decision; the observable behaviour is as written above.
* SSN (and therefore a PSNP acknowledgement) is only ever set from an LSP arrival on a
  **point-to-point** circuit, or from a sequence-number *tie* on any circuit. A LAN flood is never
  acknowledged by PSNP in this model.

### 12.4 Receiving a CSNP or PSNP — **VERIFIED** `[ls.ex]`

`isis_ls_snp_pdu_rcvd` decides `is_csnp` from the PDU type, takes the single LSP Entries TLV, returns
silently if it has zero entries, and hands the list to `isis_ls_lsp_entries_list_process`, which does
an **ordered merge** of the received entry list against the local area database (both sorted by LSP
id):

```
i = 0  (index into the received entries)   ;   j = 0  (index into the local LSP list)
new_lsps = []
while i < n_entries or j < n_local:
    cmp = -1                       if j >= n_local            # only remote has entries left
        = +1                       if i >= n_entries          # only local has LSPs left
        = compare(entry[i].lsp_id, local[j].lsp_id)           # -1 / 0 / +1
    case cmp == -1:        # the neighbour has an LSP we do not
        create a header-only LSP with this id and sequence number 0
        add it to new_lsps
        intf_fsm->psnp_required = true
        i++
    case cmp == 0:        # both have it
        if local.seq == entry.seq:                  clear SRM(local, rcvd_ix)
        elif local.seq >  entry.seq:                clear SSN(local, rcvd_ix)
                                                    set   SRM(local, rcvd_ix)
        else:  # local.seq < entry.seq, the neighbour is newer
                                                    set   SSN(local, rcvd_ix)
                                                    intf_fsm->psnp_required = true
                                                    if the circuit is point-to-point:
                                                        clear SRM(local, rcvd_ix)
        i++ ; j++
    case cmp == +1:       # we have an LSP the neighbour did not mention
        if is_csnp:                                 set SRM(local, rcvd_ix)
        j++                                         # a PSNP is only a partial list: ignore
install every LSP in new_lsps, and set SSN on the receiving interface for each
```

So:

* A **CSNP** is both a request and an advertisement: an LSP the CSNP does not mention gets SRM set
  and is pushed to the neighbour; an LSP the CSNP mentions with a newer sequence number gets SSN set
  so that the next PSNP asks for it.
* A **PSNP** is treated as a pure advertisement (the `cmp == +1` branch does nothing), which is the
  correct reading of a partial list.
* An unknown LSP id is **materialised in the local database as a header-only LSP with sequence
  number 0** and SSN set, so the next PSNP requests it. That placeholder is skipped when the SPF
  graph is built (§14.1) and is replaced by the real LSP when it arrives, because any real sequence
  number is greater than 0 — except for a genuine first LSP with sequence number 0 (§11.3).

### 12.5 Sending CSNPs and PSNPs — **VERIFIED** `[ls.ex]`

`isis_ls_snp_pdu_send(intf_fsm, type)`:

```
entries = isis_ls_lsp_entries_list_create(intf, level, type)
if entries == nil or empty:            send nothing at all
pdu = create(type, system_id_len, max_area_addrs)
set Source ID = local system id
append one LSP Entries TLV carrying `entries`
if the type is a CSNP:
    Start LSP ID = the FIRST entry's LSP id
    End   LSP ID = the LAST  entry's LSP id
send the PDU out of the interface
```

`isis_ls_lsp_entries_list_create(intf, level, type)` walks the matching area database in LSP-id order
and, for a **PSNP**, includes an LSP only if its SSN flag is set for this interface — **and clears
that flag as it does so**. For a **CSNP** it includes every LSP. Each entry carries the LSP id and
the sequence number; `remaining_life` stays 0.

`isis_ls_psnp_pdu_send` sends the level's PSNP and then clears `psnp_required`.
`isis_ls_csnp_pdu_send` just picks the level's CSNP type.

A CSNP is therefore **not** split into multiple PDUs: however large the database, one CSNP carries
all of it, and its Start/End range is the actual first and last LSP id. **VERIFIED** `[ls.ex]`.

### 12.6 Retransmission — `isis_ls_lsp_retransmit` — **VERIFIED** `[ls.ex]`

Driven by the PSNP tick (§5.8) every ⌈`Retransmit Interval`⌉ seconds:

```
lsps = isis_system_area_lsp_all_get(db, level, areas)
for each lsp in lsps:
    if SRM(lsp, intf_index):
        send a COPY of lsp out of the interface
free the temporary list
```

Note it does **not** clear SRM and does **not** check `num_up_neighbors`: on a point-to-point
circuit an LSP keeps being retransmitted until a PSNP or CSNP clears the flag, which is the intended
reliability mechanism; on a broadcast circuit SRM was already cleared by the flood, so nothing is
retransmitted there.

### 12.7 Who is allowed to send a CSNP

In ISO 10589 only the DIS sends periodic CSNPs on a LAN. In this model the CSNP timer is started by
the **first adjacency reaching `Up`** on any circuit-level (§6.3) and is never gated on
`dis_status`, so **every** router on a LAN sends periodic CSNPs, not just the DIS. **VERIFIED**
`[nbrf.c]` (the timer start site), `[intf.ex]` (the timer body), and the absence of any
`dis_status` test in either. §19.6 and T-15 record it.

---

## 13. LSP generation

`isis_ls_lsp_generate(system, level)` — **VERIFIED** `[ls.ex]` (read in full for the IPv4 paths;
the IPv6 paths are structurally identical and were read as well).

### 13.1 Guards

```
if level is neither IsisC_Level_1 nor IsisC_Level_2:          return
if (system->system_type & level) == 0:                        return
if not system->isis_active:                                   return
```

### 13.2 Header

```
lsp = create(L1_LSP or L2_LSP, system_id_len, max_area_addrs)
lsp->lsp_id  = lsp_id(system_id, pseudonode = 0, lsp_number = 0)
lsp->seq     = level_control->next_lsp_seq_num++
lsp->ip_support = system->node_ip_ver_support
lsp->bit_fields = per §2.4
```

### 13.3 Per-interface content

For every interface in `level_control->interface_lptr` (the list of interfaces that run this level),
skipping those whose coarse state is `Down`:

* **IPv4 addresses.** For the primary address and every secondary address of the interface, add the
  address to the IP Interface Addresses list. Additionally, when `level == Level_1` **or** the
  interface's circuit type is `Level_2` only, add an IP Internal Reachability entry for the
  interface's *network* address and mask with:
  * metric **10** if the interface is a loopback (the model notes this as the common vendor
    default; a Juniper vendor name computes 0 into a local variable that is then **not used** — a
    model defect, §19.8), and then `continue` without adding a neighbour entry;
  * otherwise the level FSM's configured `metric`.
  The condition is the level-1/level-2 split: a **level-2** LSP of a router whose circuit is
  level-1 or level-1-2 does **not** advertise that interface's subnet directly, because the subnet
  will be inherited from the level-1 routing table in §13.4.
* **IPv6 addresses.** The same, over the interface's global IPv6 addresses, into the Internal
  Reachable IPv6 list, with the network prefix of each address range.
* **loopback interfaces** stop here (no neighbour entry).
* **broadcast interface**: compute the OR of the `nbr_ip_ver_support` of every neighbour of this
  level that is `Up`; then, for each family that both the interface and that OR support, add **one**
  IS-Neighbours entry whose neighbour id is the **LAN id**:
  * the local FSM's `lan_id_ptr` when the local system is the DIS,
  * `dis_nbr_ptr->nbr_lan_id_ptr` when it is DIS-Other,
  with metric = the level FSM's `metric`, `intf_index` = this interface, and `nbr_addr` = the
  interface's masked network address (IPv4) or the link-local network address (IPv6). Then
  `continue` — a broadcast interface contributes exactly one neighbour entry per family, the
  pseudonode.
* **point-to-point interface**: for every neighbour of this level that is `Up` and whose family
  support matches, add an IS-Neighbours entry whose neighbour id is the **neighbour's system id with
  a zero circuit byte**, metric = the level FSM's `metric`, `intf_index` = this interface,
  `nbr_addr` = the neighbour's latched address, and **always** a TE sub-TLV carrying colour,
  maximum link bandwidth, maximum reservable bandwidth, unreserved bandwidth, TE metric and link
  delay. "Always" is not a simplification on our part: the guard is
  `intf_ptr->TE_enabled == OPC_TRUE`, and `TE_enabled` is set to `OPC_TRUE` in
  `isis_interface_create` and **never written again anywhere in the standard library** — there is no
  attribute behind it (the `TE Metrics` attribute of §16.2 is not it) and no way to turn it off.
  **VERIFIED** `[intf.ex]`, `[ls.ex]`, directory-wide grep for `TE_enabled` (two hits: the
  assignment and this test).

  The size consequence is large and easy to miss: because the sub-TLV pointer is non-null, §9.4's
  IS-Neighbours formula charges **`nbr_id_len + 55`** for every point-to-point neighbour entry in a
  generated LSP instead of `nbr_id_len + 5`, so each such entry costs 50 bytes more than the naive
  reading suggests. The *broadcast* branch above, the IPv6 point-to-point branch, the pseudonode LSP
  (§8.2) and the IIH neighbour lists (§7.2) all leave the pointer null and are charged `+ 5`;
  only the IPv4 point-to-point branch of LSP generation attaches one. T-17 is the regression guard.

A circuit with **no** `Up` neighbour still contributes its subnet (through the reachability TLV) but
no neighbour entry, so it appears as a stub.

### 13.4 Level-2 extras — **VERIFIED** `[ls.ex]`

Only when `level == Level_2`:

* **Level-1 routes are injected.** Walk the IS-IS route table; for each entry whose type is
  `IsisC_Rte_L1_Internal` and whose family matches the TLV being built, add an IP Internal
  Reachability entry with that destination prefix, the entry's cost clamped to
  `min(cost, max_link_metric)` where `max_link_metric` is the wide or narrow **link** limit for
  level 2, and `intf_index` from the entry's first next hop (or `ISISC_INTF_INDEX_INVALID` if it has
  none). This is how a level-1-2 router advertises its area's prefixes into level 2 — not through a
  summary, but one entry per level-1 route it has computed.
* **External routes are injected.** Every entry of `system->ext_route_lptr` (IPv4) and
  `ipv6_ext_route_lptr` becomes an IP External Reachability / Ext Reachable IPv6 entry with the
  redistributed metric as-is (no clamping).

Note the ordering dependency: the level-2 LSP's content depends on the level-1 **route table**, so a
level-1-2 router must have run its level-1 SPF before its level-2 LSP is meaningful. The model
resolves it in `rte_table_calc_new` (§13.7): right after a level-1 route calculation that changed
the table, a level-1-2 system calls `isis_ls_lsp_generate(system, IsisC_Level_2)` **directly and
synchronously**, with no 0.1 s damping and no minimum-generation-interval check. **VERIFIED**
`[root.c]`.

The two fields `l2_calc_force_flag` and `l2_lsp_gen_force_flag` in `IsisT_System` were meant for
this job (their comments say so) but are **dead**: the only code that reads them is
`isis_ls_satisfy_hold_and_exec`, which is itself never called (§13.6), and nothing ever sets them.
**VERIFIED** by a grep over the whole standard library: four hits, all inside that one dead
function, plus the two declarations.

### 13.5 Install and flood

```
old = isis_system_lsp_install(system, level, num_interfaces, areas, lsp)
set SRM on every interface of this level for `lsp`
if old != nil: destroy old
isis_ls_flood(system, lsp)
```

The new LSP is installed **before** the SRM flags are set, and flooding happens from the installed
copy. Note that `remaining_life` is never set here either.

### 13.6 The hold-time wrapper — `isis_ls_satisfy_hold_and_exec` — **dead code**

This function is declared in `[ls.h]`, defined in `[ls.ex]`, and **never called anywhere in the
standard model library**: a grep over every `.c` and `.h` file under `~/opnet_std/std` finds exactly
three hits — the declaration, the definition and its own `FIN` marker. **VERIFIED**.

It is documented here anyway, because it is the only place that would have applied the
`Min Generation Interval` attribute, and because a reader comparing our port against the OPNET
sources will find it. What it *would* do:

Shared by LSP generation and route calculation:

```
pick (last_performed, event_handle, threshold, forced) from (call_back_type, level, topology):
    Route_Calc: threshold = l1/l2_rt_calc_time[topology]; forced = l2_calc_force_flag (level 2 only)
    Lsp_Gen:    threshold = system->lsp_gen_time;         forced = l2_lsp_gen_force_flag (level 2 only)
    (a consumed force flag is reset)
if forced or (now - last_performed) >= threshold:
    print a line to stdout naming the node, the level and the time    # unconditional, see §20.3
    call the callback(system, level)
    if not forced: last_performed = now
else if no event is already scheduled on this handle:
    future = last_performed + threshold
    schedule_call(future, level, callback, system)
    print a line to stdout naming the node, the level and the scheduled time
    last_performed = future            # claim the slot now
```

`lsp_gen_time` is the `LS PDU Parameters.Min Generation Interval` attribute, default **5 s**, and
`IsisT_System::lsp_gen_time` is set from it in `isis_sv_init` — so the attribute **is** parsed, it is
just never used. Because the wrapper is dead, the **only** damping on LSP generation is the 0.1 s
delay of §4.2 plus the "one pending event at a time" guard on `isis_lsp_gen_evh1` /
`isis_lsp_gen_evh2`. A storm of topology changes inside 0.1 s therefore produces one LSP; a change
every 0.2 s produces an LSP every 0.2 s, regardless of `Min Generation Interval`. §19.10 and T-20
record it.

### 13.7 `rte_table_calc_new(system, code)` — the real route-calculation callback — **VERIFIED** `[root.c]`

`isis_routing_table_calc` (§4.3) schedules **this** function, with `code` an
`IsisT_Rte_Wrapper_Call_Code` naming the (level, topology) pair. For each of the four codes it:

1. optionally traces the route table before the calculation;
2. runs `isis_system_route_table_calc(system, level, topology)` and keeps its boolean "the table
   changed" result;
3. runs `isis_system_old_routes_update(system, ip_route_table, l1_changed, l2_changed, family)` to
   push adds, changes and deletions into the IP common route table;
4. **only for an L1 code on a system whose type is exactly `IsisC_Level_1_2`, and only when the L1
   table changed**: calls `isis_ls_lsp_generate(system, IsisC_Level_2)` immediately, in the same
   event, so that the new level-1 routes appear in the level-2 LSP (§13.4);
5. for an unrecognised code: a fatal simulation error;
6. at the very end, for every code, fires an OMS convergence trigger with the current time
   (`oms_routing_convergence_event_trigger(..., convg_handle, cur_time, nil)`).

Note that step 4 means a level-1-2 router emits a level-2 LSP with a **fresh sequence number** on
every level-1 route change, with no damping at all, and that the level-2 LSP generated this way is
flooded from inside the route-calculation event.

---

## 14. SPF, the area graph, metrics and route installation

### 14.1 Building the area graph — `isis_system_area_graph_get` — **VERIFIED** `[sys.ex]`

The graph is cached per (area database, graph type, topology) and rebuilt only when the matching
dirty flag is set:

```
pick (graph, dirty_flag) from graph_type and topology:
    IsisC_Metric    -> area_graph_ptr[topology], dirty_flag[topology]
    IsisC_TE_Metric -> te_graph_ptr, te_dirty_flag          (IPv4 only; IPv6 is a fatal error)
    IsisC_Delay     -> delay_graph_ptr, delay_dirty_flag    (IPv4 only; IPv6 is a fatal error)
if graph != nil and not dirty:          return graph
if graph != nil:                        destroy it
graph = new graph
# pass 1: one vertex per LSP
for each LSP in the area database:
    if LSP->seq == 0:                                   skip      # the §12.4 placeholder
    if the LSP's ip_support does not cover `topology`:  skip
    create an IsisC_Graph_Node_IS vertex whose state is the LSP
# pass 2: edges
for each LSP in the area database (same topology filter, but NOT the seq == 0 filter):
    isis_system_graph_edges_create(graph, LSP, graph_type, topology)
attach the area database as the graph's client state
prg_djk_graph_init(graph)
isis_system_graph_edge_weights_set(graph, graph_type)
register the consider procedure (isis_system_prg_djk_consider_proc for IsisC_Metric)
clear the dirty flag
```

Note the asymmetry between the two passes: pass 2 does **not** repeat the `seq == 0` test. That is
safe only by accident, and the accident is load-bearing. `isis_system_graph_edges_create` begins by
looking the **source** vertex up and calls `isis_fatal_error` (which is `op_sim_end`, §1.2) when it
is absent — so if a sequence-0 placeholder ever reached pass 2 the simulation would **abort**, not
quietly produce no edges. It never does, because `isis_ls_snp_entry_new` builds the placeholder with
`isis_pdu_create`, which leaves `ip_support` at `IsisC_No_IP`, and the **topology filter** in pass 2
then rejects it for both topologies. **VERIFIED** `[ls.ex]` (`isis_ls_snp_entry_new`), `[pdu.ex]`
(`isis_pdu_lsp_create` sets `ip_support = IsisC_No_IP`), `[sys.ex]` (both passes and the fatal
error). Our port tests the sequence number in both passes explicitly rather than relying on the
`ip_support` coincidence.

The same `ip_support == IsisC_No_IP` has a second effect worth knowing: `isis_system_lsp_install`
keys the dirty flags and `last_update_time` off the installed LSP's `ip_support` (§11.2), so
installing a placeholder marks **nothing** dirty and does **not** advance `last_update_time` —
materialising a placeholder never by itself triggers an SPF.

`isis_system_graph_edges_create(graph, lsp, type, topology)` — **VERIFIED** `[sys.ex]`:

```
src = vertex_lookup(IS, lsp->lsp_id)       # fatal error if absent
# --- IS neighbours become IS->IS edges ---
tlv = the LSP's IS Neighbors TLV (IPv4 topology) or IS IPv6 Neighbors TLV (IPv6 topology)
for each entry e in that TLV:
    dst = vertex_lookup(IS, e->nbr_id)
    if dst == nil:                         continue      # we do not have that LSP yet
    if dst == src:                         continue      # no self loops
    if graph_type != IsisC_Metric and e has no TE sub-TLV:  continue
    edge = insert_simplex_edge(src -> dst)
    edge client state = the neighbour entry (so the next-hop interface and address are reachable)
# --- IP reachability becomes IS->ES edges ---
tlv = the LSP's IP Internal Reachability TLV / Internal Reachable IPv6 TLV
for each entry r in that TLV:
    dst = vertex_lookup(ES, r)             # keyed by the prefix
    if dst == nil: dst = create ES vertex with state r
    edge = insert_simplex_edge(src -> dst)
    edge client state = r
```

So the graph has two vertex kinds — `IsisC_Graph_Node_IS` (a router or a pseudonode, keyed by LSP
id) and `IsisC_Graph_Node_ES` (an IP prefix, keyed by the address range) — and only **simplex**
edges, each anchored at the LSP that advertised it. A link is therefore only usable in the direction
in which it was advertised: a one-way adjacency produces a one-way edge, and a two-way adjacency
produces two edges. Edge weights come from the entry's `metric` field
(`isis_system_graph_edge_weights_set`; **UNVERIFIED** in the exact mapping for the TE and delay
graph types, which I did not read).

### 14.2 `isis_system_route_table_calc(system, level, topology)` — **VERIFIED** `[sys.ex]`

```
area_db = the (level, area) database        # if there is none: return false
if last_calc_time[level][topology] > area_db->last_update_time[topology]:
    return false                            # nothing changed since the last calculation
graph = area_graph_get(area_db, IsisC_Metric, topology)
root  = vertex_lookup(IS, lsp_id(system_id, 0, 0))
if root == nil:  return false               # our own LSP is not in the database yet
prg_djk_single_source_compute(root)

max_path_metric = wide or narrow PATH limit for this level (per the level's metric-style option)
rte_type        = IsisC_Rte_L1_Internal for level 1, IsisC_Rte_L2_Internal for level 2

# --- destinations: every ES vertex ---
for each ES vertex v:
    d = path_cost(root, v)
    if d > max_path_metric:                 continue
    next_hops     = prg_djk_next_hops_get(root, v)
    psn_next_hops = isis_system_nh_psn_resolve(root, v, next_hops)
    isis_system_route_install(system, rte_type, v.prefix, d, next_hops, psn_next_hops, topology)

# --- a level-1-only system also injects a default route ---
if system->system_type == IsisC_Level_1:
    min_d = max_path_metric ; best = []
    for each IS vertex w:
        lsp = w.state
        if not (lsp->bit_fields & ISISC_LSP_LEVEL_2):          continue
        if not (lsp->bit_fields & ISISC_LSP_DEFAULT_METRIC):   continue
        d = path_cost(root, w)
        if   d <  min_d:  min_d = d ; best = [w]       # note: if / else if, not two ifs
        elif d == min_d:  best.append(w)
    if best is not empty:
        union the next-hop vectors of every w in best
        install 0.0.0.0/0 (or ::/0) with type IsisC_Rte_L1_Internal and cost min_d

# --- level 2 also injects external routes ---
if level == IsisC_Level_2:
    for each IS vertex w != root:
        lsp = w.state
        if the LSP id is a pseudonode LSP id:        continue
        d = path_cost(root, w)
        if d == (unsigned)-1:                        continue      # unreachable
        next_hops / psn_next_hops as above
        for each entry e in w's IP External Reachability (or Ext Reachable IPv6) TLV:
            m = d + e->metric
            if m > max_path_metric:                  continue
            install e->prefix with type IsisC_Rte_External and cost m
last_calc_time[level][topology] = now
prg_djk_graph_cache_disable(graph)
return true
```

Points a port must get right:

* The SPF is a **single-source Dijkstra on the whole area graph**, with the Dijkstra package
  computing equal-cost next hops; the model does not implement the two-stage ISO algorithm (PATHS /
  TENT) and has no notion of "leaf" processing. All equal-cost paths survive as next hops.
* The **path metric limit** applies to the *path*, not the link: `1023` for narrow, `2^32 − 2^25`
  for wide. A destination beyond it is silently skipped. The **link** limit (63 / 16 777 215) is
  applied when an interface metric is read (§16) and when level-1 routes are injected into the
  level-2 LSP (§13.4).
* A level-1-**only** router gets a default route to the nearest router whose LSP has the level-2 and
  default-metric bits, with equal-cost multipath across all nearest such routers. A level-1-2
  router does **not** install this default route (the `system_type == IsisC_Level_1` test is exact
  equality, not a bitmask test). Two details of the search: `min_d` starts at `max_path_metric`, not
  at infinity, so a candidate at exactly the path limit is admitted through the equality branch and
  one beyond it (including an unreachable vertex, whose cost is `(unsigned)-1`) is rejected by both;
  and the two branches are `if` / `else if`, so a strictly better candidate replaces the list rather
  than being appended to it twice.
* External routes are found by walking the level-2 LSPs of other routers, so the cost of an external
  destination is *distance to the advertiser* + *the advertised metric*, with no internal/external
  metric-type distinction (§19.7).
* `isis_system_nh_psn_resolve(root, dest, next_hops)` resolves a next hop that is a **pseudonode**
  into the real router behind it. **VERIFIED** `[sys.ex]` (read in full). It returns a *parallel*
  vector of the same length as `next_hops`, in which element `i` is:
  * `nil` if `next_hops[i]` already leads to a real IS or to an ES (and it returns immediately, with
    an all-`nil` vector, as soon as it sees a next hop whose target vertex is an ES — the
    destination is directly attached);
  * otherwise the **second** edge of a shortest path whose **first** edge is exactly `next_hops[i]`,
    i.e. the pseudonode → router edge.

  When the same pseudonode has **several** equal-cost routers behind it, the function **appends** to
  both vectors — a repeat of the original pseudonode edge to `next_hops` and the extra second edge
  to its own — so a LAN with two equal-cost exits yields **two** next hops. Note that it mutates the
  caller's `next_hops` vector, which the caller destroys right afterwards. A port should return a
  single list of (first edge, second edge) pairs instead; the behaviour is the same.

### 14.3 Narrow vs wide metrics — **VERIFIED** `[root.c]`, `[sys.ex]`, `[ls.ex]`

The `Metric Style` attribute is read per level and the **only** thing it does is set
`ISISC_OPT_WIDE_METRICS_L1` / `_L2` when the value is `ISISC_METRIC_STYLE_WIDE` (2). The value
`ISISC_METRIC_STYLE_BOTH` (3) therefore behaves exactly like **Narrow**, because the test is
equality against `WIDE`. Those two bits then select:

| used at | narrow | wide |
|---|---|---|
| clamping a configured interface metric (`isis_intf_info_parse`) | 63 | 16 777 215 |
| clamping a level-1 route's cost injected into the level-2 LSP | 63 | 16 777 215 |
| the maximum acceptable path cost in SPF | 1023 | 4 261 412 864 |

Nothing else changes: there is one metric encoding, one `unsigned int metric` per TLV entry, no
sub-TLVs for wide metrics and no narrow/wide TLV type distinction. **VERIFIED** `[root.c]`,
`[sys.ex]`, `[tlv.ex]`. §19.4 records the consequence.

A configured metric above the limit is clamped **and** logged
(`isisnl_intf_metric_too_large`, a configuration warning). Note the level-2 branch of
`isis_intf_info_parse` passes `IsisC_Level_1` and `max_l1_metric` to that logger even when it is
clamping a level-2 metric — a cosmetic model defect that changes only the log text. **VERIFIED**
`[root.c]`.

### 14.4 Route installation into the IS-IS table — `isis_system_route_install` — **VERIFIED** `[sys.ex]`

```
now = sim_time()
find an existing entry with exactly this destination prefix (linear scan, first match)
if found:
    if found->rte_type < rte_type:              # a numerically smaller type is BETTER
        found->last_update_time = now ; return false      # keep the existing route
    if found->last_update_time < now:           # first time this prefix is touched in this SPF run
        remember it as last_calc_rte_entry_ptr and REMOVE it from the table
    elif found->last_update_time == now:
        last_calc_rte_entry_ptr = found->last_calc_rte_entry_ptr
    if found->last_update_time == now:          # both computed in this same SPF run: compare
        if found->rte_type > rte_type or (same type and found->cost > distance):
            remove and destroy `found`                     # the new one wins
        elif found->rte_type == rte_type and found->cost == distance:
            add the new next hops to `found` (ECMP merge) ; return true
        else:
            return false                                   # the existing one wins
entry = new route entry { prefix, cost = distance, rte_type, last_update_time = now,
                          last_calc_rte_entry_ptr }
insert `entry` into the table sorted by prefix (descending, see below)
add the next hops from the vectors
return true
```

The route-type preference is therefore **L1 internal (1) better than L2 internal (2) better than
external (3)**, matching ISO 10589's preference order, and it is expressed as a plain integer
comparison on `IsisT_Rte_Type`.

`last_update_time` is used as an "touched in this SPF run" marker, which is what lets the level-1 and
level-2 calculations of one event overwrite each other correctly while two separate next-hop
contributions in the *same* run merge into ECMP. `last_calc_rte_entry_ptr` keeps the previous run's
entry so that the IP-table update step can tell an add from a change.

The sort comparator `isis_system_rte_entry_compare` calls
`inet_address_range_compare(&val2->dest_address, &val1->dest_address)` — arguments **swapped**, so
the table is sorted in descending prefix order. A port should note the order because it is what the
`cmp == ±1` merge of §12.4 and the route-table print depend on. **VERIFIED** `[sys.ex]`.

### 14.5 Pushing routes into IP — **VERIFIED** `[root.c]`, `[sys.ex]` (scanned)

After both levels have been calculated, `isis_system_old_routes_update(system, ip_table, ...)` walks
the IS-IS table and the previous run's entries to (1) add new IS-IS routes to the IP common route
table, (2) update entries whose cost or next-hop set changed, and (3) delete entries that no longer
exist. `isis_route_install` (registered as the table's `inet_install_proc`) is the hook IP calls
back; `isis_system_route_add` / `_delete` / `_update` are the three primitives. The administrative
distance IS-IS installs with is the `Administrative Weight` attribute, default **115**, optionally
overridden per prefix by the `Administrative Weight (Prefix)` table. **VERIFIED** `[root.c]`
(the attribute reads and `ip_rte_support_per_prefix_admin_weights_parse`), `[defs.h]`
(`IsisT_Rte_Table::admin_weight`, `isis_per_prefix_distance_array_pptr`). **UNVERIFIED**: the
line-by-line behaviour of `isis_system_old_routes_update`.

A node that **fails** has every IS-IS route deleted from the IP table immediately (§4.4).

---

## 15. Level-1 / level-2 interaction, external routes, redistribution

### 15.1 The L1/L2 boundary — **VERIFIED** `[ls.ex]`, `[sys.ex]`, `[root.c]`

The model's level interaction is exactly four mechanisms:

1. **Circuit type consistency.** `isis_intf_info_parse` rejects any interface whose configured
   circuit type names a single level that the system itself does not run — i.e. the two crossed
   combinations of a single-level circuit on the other single-level system type — logging
   `isisnl_misconfigured_interface` (configuration warning) and skipping the interface. A
   level-1-2 circuit on a single-level system is silently narrowed to that system's level.
2. **Level-1 prefixes into level 2.** A level-1-2 router's level-2 LSP carries one IP Internal
   Reachability entry per level-1 route in its own route table (§13.4), metric clamped to the
   level-2 link limit. There is no summarisation: `Address Summarization` is never read.
3. **Default route down into level 1.** A level-1-**only** router installs a default route towards
   the nearest router advertising the level-2 + default-metric bits (§14.2).
4. **No route leaking.** Level-2 prefixes are never injected into a level-1 LSP. The
   `Routes Propagation` attribute, which exposes exactly this ("Level 2 to 1"), and the per-protocol
   `Target Level`, are never read. **VERIFIED** by directory grep. §19.1 records it.

A level-1-2 router runs both SPFs over two different graphs built from two different databases, and
the two results meet only in the shared IS-IS route table, where the type preference of §14.4
decides.

### 15.2 The attached bit — **VERIFIED** `[sys.ex]`, `[ls.ex]`

What ISO 10589 calls the ATT (attached) bit is, in this model, the pair of LSP bits
`ISISC_LSP_LEVEL_2` and `ISISC_LSP_DEFAULT_METRIC`, both set unconditionally by any level-2-capable
router (§2.4). There is **no** test of whether that router actually has a level-2 adjacency or can
reach another area, so a level-1 router will install a default route towards a level-1-2 router whose
level-2 side is completely isolated. §19.1 and T-21 record it.

### 15.3 Redistribution intake — **VERIFIED** `[root.c]`

`isis_redist_init(redist_objid)` reads the `Default Metric` and then, for every protocol index in
`0 .. IPC_DYN_RTE_NUM-1`, calls `isis_redist_set`. It also registers three callbacks for the IS-IS
process id: route-map match/alter, route-policy match/alter, and a route-entry print procedure.

`isis_redist_set(route_proto, attr_row, default_metric)`:

```
map route_proto to the attribute name: "Directly Connected", "Static", "BGP", "OSPF",
    "EIGRP", "IGRP", "IS-IS", "RIP", "RIPng"; IPC_DYN_RTE_CUSTOM takes the default metric
    directly and installs a redistribution-matrix entry; anything else returns
rows = the number of sub-rows under that attribute; zero rows means redistribution is off
if rows > 1 and the protocol is neither EIGRP nor OSPF:  rows = 1
for each row:
    if its `Redistribution` boolean is false:            continue
    source instance id: OSPF -> from the `Process Tag` string; EIGRP -> from `AS Number`;
                        everything else -> IPC_NO_MULTIPLE_PROC
    if that id equals our own process id:                continue      # no self-redistribution
    metric = the row's `Metric`
    if metric == -1 ("Use Default Metric"):
        if default_metric == -1 ("Not Configured"):
            ask ip_rte_support_default_metric_get(src, ISIS, vendor, os_version) and interpret it;
            if the interpretation disables redistribution: continue
        metric = default_metric
    BGP only: read `Redistribution Type` (EBGP only vs IBGP and EBGP)
    read `Route Map / Route Policy`; "None" means no policy
    if a non-IOS-XR policy is attached and the metric is still invalid and the policy has no
        "set metric" clause:                             continue
    install a redistribution-matrix entry (ISIS <- source, metric) in the IP common route table
```

The default metric for a redistributed route when nothing else applies is **20** (the symbol in the
attribute's map), and `Not Configured` (−1) combined with `Use Default Metric` (−1) means "ask IP for
the vendor default and possibly do not redistribute at all". **VERIFIED** `[root.c]`, `[attr]`.

### 15.4 External route events — **VERIFIED** `[root.c]`

`isis_ext_route_info_process(ici)`:

```
info = ici["redist info"]            # IpT_Redist_Ici_Info
route = info->rte_table_entry ; redist_type = info->redist_type
family = the family of route->dest_prefix
required = IsisC_IPv4 or IsisC_IPv6 accordingly
list = system->ext_route_lptr (v4) or system->ipv6_ext_route_lptr (v6)
if the node does not support `required`:        destroy the ICI and the info; return false
best = isis_redist_get_best_route(redist_type, route, &src_proto)
if best == nil:                                  # the route was withdrawn
    find the entry in `list` with an equal prefix, remove and destroy it
else:
    isis_system_ext_route_add(list, best)
destroy the ICI and the info
```

So the external route list holds one `IsisT_Inet_Ext_Reach_Info` per prefix (prefix, metric, up/down
bit, interface index), it is rebuilt from IP's redistribution decisions, and §13.4 copies it into
every level-2 LSP.

The wrapper around it, now **VERIFIED** `[root.c]` in full: the `EXT_ROUTE` transition action
`isis_ext_route()` fetches the interrupt's ICI and calls `isis_ext_route_process(ici)`, which first
checks the ICI's format name is exactly `ip_ext_route` and **silently returns** (leaking nothing,
processing nothing) if it is not; otherwise it runs `isis_ext_route_info_process` above and, if that
returned "redistribute" **and** `isis_ls_change_ext_evh` has no pending event, posts
`op_intrpt_schedule_self(op_sim_time(), ISISC_LS_L2_EXT_ROUTE_CODE)` — a self interrupt with code 11
at the **current** time, with no delay of its own, which the `LS_CHANGE` condition then picks up and
§4.2 damps by 0.1 s / 0.5 s.

The `up_bit` field of `IsisT_IPv6_Reach_Info` (the RFC 5308 up/down bit used for leak-loop
prevention) exists in the structure and is never set or read. **VERIFIED** `[defs.h]`, grep.

---

## 16. Attributes: exact names and defaults

The whole tree hangs off one node-level compound attribute, promoted by router node models as
`isis.IS-IS Parameters` (**VERIFIED** `[attr]`, and the promotion list of
`ethcoax/ethcoax2_slip8_gtwy_adv.nd.m`). The path the code walks is

```
IS-IS Parameters                                   (1 row)
├── Processes                                      (1 row; the model only ever reads row 0)
│   ├── Process Tag                                (string, no simulation effect)
│   └── Process Parameters                         (1 row)  <-- everything below lives here
└── Interface Information                          (one row per IP interface, matched by name)
```

**VERIFIED** `[root.c]` (`isis_sv_init` walks exactly this path and takes child 0 at each level;
multiple IS-IS processes are **not** supported even though the attribute allows them).

### 16.1 Process Parameters — **VERIFIED** `[attr]` for every name, default and enumeration below

| attribute | type / units | default | read by the simulation? |
|---|---|---|---|
| `Startup Parameters.Start Time` | distribution, seconds | `constant (0.0)`, **clamped up to 10 s** | **yes** |
| `Startup Parameters.Overload Bit` | Disabled / Enabled | Disabled | no |
| `Startup Parameters.Overload Timeout` | seconds / `N/A` / `Wait for BGP` | `N/A` | no |
| `Startup Parameters.Overload Suppress` | None / Interlevel / External / Interlevel and External | None | no |
| `Network Entity Titles` | table of `Network Entity Title` strings | empty (`Specify...`) | **yes** |
| `System Type` | Level-1 / Level-2 / Level-1-2 | **Level-1-2** | **yes** |
| `Metric Style.Level-1` | Narrow / Wide / Both | **Wide** | **yes** (only `== Wide` matters) |
| `Metric Style.Level-2` | Narrow / Wide / Both | **Wide** | **yes** (same) |
| `Address Summarization` | table (Address, Subnet Mask, Metric, Level) | None | no |
| `Administrative Weight` | integer, symbols 20/90/100/110/115/120/170/220 | **115** | **yes** |
| `Administrative Weight (Prefix)` | table (Administrative Weight, IP Address, Wildcard, Route Filter) | None | **yes** (parsed into a per-prefix distance array) |
| `SPF Calculation Parameters.Level-N.Minimum Interval` | seconds | **5.0** | **yes** |
| `SPF Calculation Parameters.Level-N.Initial Wait` | milliseconds | **5000.0** | no |
| `SPF Calculation Parameters.Level-N.Wait Time Increment` | milliseconds | **5000.0** | no |
| `SPF Calculation Parameters.Level-N.Prefix Priority` | table (Priority, Access List, Tag) | Default | no |
| `Hello Padding` | Disabled / Enabled | **Enabled** | parsed into an option bit that is never tested |
| `Sticky DR` | Disabled / Enabled | Disabled | parsed into an option bit that is never tested |
| `Partition Handling` | No Special Handling / Suppress Partitioned Areas / Repair Partitioned Areas | No Special Handling | no |
| `LS PDU Parameters.Max Lifetime.Level-N` | seconds | **1200** | no |
| `LS PDU Parameters.Zero Age Lifetime` | seconds | **60.0** | no |
| `LS PDU Parameters.Min Generation Interval` | seconds | **5.0** | parsed into `lsp_gen_time`, then never used (§13.6) |
| `LS PDU Parameters.Refresh Interval.Level-N` | seconds | **900** | no |
| `LS PDU Parameters.Max Size` | bytes | **1492** | no |
| `LS PDU Parameters.Authentication.Level-N Password` | string | `<Not Set>` | no |
| `Multipath Routes Threshold` | integer, symbol `Default` | `Default` = **6** | no |
| `System ID Length` | bytes, range 1…8, symbol `Default` | `Default` = **6** | **yes** |
| `Maximum Area Addresses` | integer, range 1…254, symbol `Default` | `Default` = **3** | **yes** |
| `Redistribution` | Disabled / Enabled / `Default Metric` / `Routing Protocols` / `All w/ Default Metric` | Disabled | **yes** |
| `Redistribution.Default Metric` | integer, symbols `Not Configured`, `20` | `Not Configured` (−1) | **yes** |
| `Redistribution.Routing Protocols.<proto>.Redistribution` | Disabled / Enabled | Disabled | **yes** |
| `Redistribution.Routing Protocols.<proto>.Metric` | integer, symbol `Use Default Metric` | `Use Default Metric` (−1) | **yes** |
| `Redistribution.Routing Protocols.<proto>.Route Filter` | prefix list | None | no |
| `Redistribution.Routing Protocols.<proto>.Route Map / Route Policy` | label | None | **yes** |
| `Redistribution.Routing Protocols.<proto>.Target Level` | Level-1 / Level-2 / Level-1-2 | **Level-2** | no |
| `Redistribution.Routing Protocols.<proto>.Metric Type` | Internal / External | Internal | no |
| `Redistribution.Routing Protocols.BGP.Redistribution Type` | EBGP Only / IBGP and EBGP | EBGP Only | **yes** |
| `Redistribution.Routing Protocols.EIGRP.AS Number` | integer | — | **yes** |
| `Redistribution.Routing Protocols.OSPF.Process Tag` | string | — | **yes** |
| `Redistribution Limit.Maximum Prefixes Allowed` | integer | **1000** | no |
| `Redistribution Limit.Threshold` | percent | **75** | no |
| `Redistribution Limit.Warning Only` / `.Withdraw` | — | — | no |
| `Route Filters.Send Filter` / `.Receive Filter` | prefix list | None | no |
| `Routing Policies` | table (Route Map / Route Policy, Applicable Direction) | `<Not Set>` / `In` | no |
| `Dynamic Hostname` | — | — | no |
| `Authentication.Area Password` | string | `<Not Set>` | no |
| `Authentication.Domain Password` | string | `<Not Set>` | no |
| `Nonstop Forwarding.Type` | Cisco / IETF | — | no |
| `Nonstop Forwarding.Interface Timer` | seconds | **10** | no |
| `Nonstop Forwarding.Interface Expires` | resends | **3 resends** | no |
| `Nonstop Forwarding.Lifetime` | seconds | **60** | no |
| `Address Family Configuration.Address Family` | IPv4/IPv6 × Unicast/Multicast | IPv4 - Unicast | no |
| `Address Family Parameters.Adjacency Check` | Disabled / Enabled | **Enabled** | no |
| `Address Family Parameters.Default Information Originate` | Disabled / Enabled (+ `Route Policy`) | Disabled | no |
| `Address Family Parameters.ISPF.Level-N` | Disabled / Enabled | Disabled | no |
| `Address Family Parameters.Routes Propagation.Propagate From` | Level 1 to 2 / Level 2 to 1 | Level 1 to 2 | no |
| `Address Family Parameters.Routes Propagation.Distribute Access List` | ACL name | None | no |
| `OSType` | — | IOS XR | no |

The `<proto>` rows exist for `Directly Connected`, `Static`, `BGP`, `EIGRP`, `IGRP`, `IS-IS`, `OSPF`,
`RIP` and `RIPng`; each can be set to the symbolic values `No Redistribution` (the default) or
`Redistribute w/ Default`, or expanded. **VERIFIED** `[attr]`, `[root.c]`.

### 16.2 Interface Information — one row per interface — **VERIFIED** `[attr]`, `[root.c]`

| attribute | type | default | read by the simulation? |
|---|---|---|---|
| `Name` | string, read-only | `N/A` | the row is **matched** by it |
| `Status` | Disabled / Enabled, read-only | Disabled; set from IP's `Routing Protocol(s)` | effectively yes, via IP |
| `Silent Mode` | Disabled / Enabled | Disabled | no |
| `Process` | the owning process tag | — | no |
| `Interface Type` | Point-to-Point / Broadcast | **Point-to-Point** | **yes** |
| `Circuit Type` | Level-1-only / Level-2-only / Level-1-2 | **Level-1-2** | **yes** |
| `Priority.Level-N` | integer 0…2³¹−1, symbols `0`, `32`, `64` | **64** | **yes** |
| `Metrics.Level-N` | integer, symbol `10` | **10** | **yes** (clamped, §14.3) |
| `TE Metrics.Level-N` | integer, symbols `IGP Metric`, `10` | `IGP Metric` | via the IP/MPLS interface data, not this attribute |
| `Timers.CSNP Interval.Level-N` | seconds, symbol `10` | **10.0** | **yes** |
| `Timers.Hello Interval.Level-N` | seconds, symbol `10` | **10.0** | **yes** |
| `Timers.Hello Multiplier.Level-N` | integer, symbol `3` | **3** | **yes** |
| `Timers.LSP Interval` | milliseconds | **33.0** | no |
| `Timers.Retransmit Interval` | seconds | **5.0** | **yes** (as a tick count, §5.8) |
| `Timers.Retransmit Throttle Interval` | milliseconds | **33.0** | no |
| `Hello Padding.Level-N` | Disabled / Enabled / Sometimes | Enabled | no |
| `Mesh Group` | None / Blocked | None | no |
| `Fastflood Threshold.Level-N` | integer, symbol `10` | **10** | no |
| `Tag` | integer 1…2³²−1 | None | no |
| `LDP Synchronization.Level-N` | Disabled / Enabled | Disabled | no |
| `Authentication.Level-N Password` | string | `<Not Set>` | no |
| `Subinterface Information` | the same table for sub-interfaces | None | the rows are matched like interfaces |

Three derived values a port must compute the same way (**VERIFIED** `[root.c]`, `[intf.c]`):

```
wait_interval        = Hello Interval × 1.5                    # per (interface, level)
lan_dis_iih_interval = Hello Interval ÷ Hello Multiplier        # the DIS's faster hello
advertised hold time = (int)(current IIH interval × Hello Multiplier)
p2p_iih_send_interval = Hello Interval, except on a point-to-point Level-1-2 circuit,
                        where it is min(L1 Hello Interval, L2 Hello Interval)
ish_send_interval     = the same value as p2p_iih_send_interval
```

With the defaults: hello 10 s, hold 30 s (non-DIS) or 10 s (DIS), wait 15 s, DIS hello 3.3333 s,
CSNP 10 s, PSNP tick 1 s, LSP retransmission every 5 s.

Interfaces are matched to attribute rows by the IP interface **name**, through a lookup table the
model builds once over `Interface Information`, `Loopback Interfaces` and `Tunnel Interfaces`
(`ip_rte_proto_intf_attr_objid_table_build`). An interface that runs IS-IS but has no matching row
is **skipped in silence** by the model (`isis.pr.c`, `if (intf_objid == OPC_OBJID_INVALID) continue;`);
`isisnl_missing_interface_attr_row` is defined and has no call site anywhere in the library, so our
port deliberately calls the writer where the model stays quiet (§24.15, open item 13).

Both that lookup and that `continue` sit **inside** the model's `! ip_rte_intf_is_loopback` branch,
so a **loopback needs no `Interface Information` row at all**: it is created, given the system's own
circuit type, inserted into both level interface lists and the system interface table, and
`continue`d before any row attribute is read (§24.16). A loopback therefore never uses the row's
`Retransmit Interval` either — it has no interface FSM to retransmit from. Our port does the same;
doing the row lookup first would drop the loopback and with it the prefix every other router in the
area routes to. An interface
is considered to run IS-IS when IP's own interface record lists `IpC_Rte_Isis` (IPv4) or
`IpC_Rte_Misis` (IPv6) in its `routing_protocols` and the corresponding family is active; a
shut-down interface is skipped. **VERIFIED** `[root.c]`.

A **loopback** interface that runs IS-IS is given the system's own system type as its circuit type,
is inserted into both level interface lists and the interface table, and gets **no** interface FSM —
`isis_intf_info_parse` `continue`s before creating one. Its only effect is that its address appears
in LSPs with metric 10 (§13.3). **VERIFIED** `[root.c]`, `[ls.ex]`.

### 16.3 Simulation-wide attributes — **VERIFIED** `[log.ex]`, `[ls.ex]` (the globals)

| name | meaning |
|---|---|
| `Isis_Sim_Efficiency` (global boolean) | when enabled, all periodic IS-IS timers stop once `now + interval >= Isis_Stop_Time` |
| `Isis_Stop_Time` (global double) | the time the above compares against |
| `ISISC_CONF_LOG_LIMIT` | maximum `Configuration`-category log entries, default **25** |
| `ISISC_PROTO_LOG_LIMIT` | maximum `Protocol`-category log entries, default **25** |
| `ISISC_RESULTS_LOG_LIMIT` | maximum `Results`-category log entries, default **25** |
| `ISISC_LOW_LEV_LOG_LIMIT` | maximum `Lowlevel`-category log entries, default **25** |

The last two are read with a copy-paste defect: the code tests for the existence of
`ISISC_RESULTS_LOG_LIMIT` / `ISISC_LOW_LEV_LOG_LIMIT` but then fetches the value of
`ISISC_CONF_LOG_LIMIT` into the results and low-level variables. So those two limits take the
*configuration* limit's value whenever their own attribute happens to be present, and keep the
default 25 when it is not. **VERIFIED** `[log.ex]`.

---

## 17. Timers (summary card)

| timer | owner | period (default) | source | what it does when it fires |
|---|---|---|---|---|
| start | root | 10.0 s (`Start Time`, floored at `ISISC_DEFAULT_START_TIME`) | self interrupt, code 0 | bring interfaces up, replay parked interrupts |
| LAN IIH | interface FSM | 10.0 s; 3.3333 s while DIS | `schedule_call` | send a LAN IIH |
| ISH | interface FSM (p2p) | 10.0 s | `schedule_call` | send an ISH |
| P2P IIH | neighbour FSM | 10.0 s | `schedule_call` | send a point-to-point IIH |
| wait | interface FSM | 15.0 s, single shot | self interrupt, code 22 | leave `Waiting` for `Calc DIS` |
| hold | neighbour FSM | the received IIH's Holding Time (30 s, or 10 s from a DIS); **armed only in `Up`**, so a neighbour that never reaches `Up` has no hold timer at all (§6.2) | `schedule_call` | destroy the neighbour |
| CSNP | interface FSM | 10.0 s | `schedule_call` | send a CSNP listing the whole level database |
| PSNP tick | interface FSM | **1.0 s, fixed** | `schedule_call` | send a PSNP if one is pending; every ⌈5⌉ ticks also retransmit every SRM-flagged LSP |
| LSP generation | root | 0.1 s after a link-state change, one pending at a time per level | `schedule_call` | build, install and flood this level's LSP |
| route calculation | root | 0.5 s after a link-state change, then `max(0, Minimum Interval − time since last)` | self interrupt (40/41) then `schedule_call` | SPF for (level, topology), push to IP |

Everything is driven from `op_intrpt_schedule_call` except the start, wait and route-calculation
triggers; nothing uses a stat wire or an interrupt port. **VERIFIED** throughout §4–§13.

---

## 18. Statistics

### 18.1 Where the statistic names come from — **VERIFIED** `[attr]`, `[root.c]`, node model

> **CORRECTED 2026-12-17.** This section said twice that the `isis` process model declares **no
> statistics of its own** and that there is no global `ISIS.Traffic Sent (bits/sec)`, the latter
> with a note that an earlier draft had listed one in error. **Both claims were wrong.** The
> earlier conclusion came from searching only the embedded C block. Re-measured twice,
> independently: `strings -n 6 isis.pr.m` prints **nine** statistic names outside the C block, at
> file offsets in the 392–394 kB range, and the declaration table's count words are **6 then 3** —
> cross-validated by decoding the installation's `rsvp` model the same way, whose fifteen
> registration calls are countable in its C body and split 13 local / 2 global, and whose table
> carries exactly 13 then 2 in the same positions. See
> `sim/validation/cases/isis-l1-l2-convergence.md` section 2, which found it.

The `isis` process model **does** declare a statistic interface: **six local and three global**.

| | names |
|---|---|
| local (6) | `Router Convergence Activity`, `Router Convergence Duration` in group `ISIS`; `Traffic Sent (bits/sec)` and `Traffic Received (bits/sec)` in **each** of the groups `ISIS` and `ISIS Process` |
| global (3) | `Network Convergence Activity`, `Network Convergence Duration (sec)` in group `ISIS`; and **a global `Traffic Sent (bits/sec)` in group `ISIS`**, described in the file as the network-wide total |

What survives of the original conclusion, and it is the half that matters for behaviour: **none of
the nine is ever registered by code under the installation's `isis/` tree.** There is no
`op_stat_reg`, `op_stat_write` or `Stathandle` in any of the fourteen `.ex.c` files or three
`.pr.c` files. **VERIFIED** by a grep over `~/opnet_std/std/isis/*.c` (zero hits for all three
identifiers). A declared interface that nothing registers writes no sample, so the reference
produces none of these statistics in any run — which is why an IS-IS case can compare forwarding
tables and nothing else.

**Our gap, from this correction: closed 2026-12-17.** We registered `ISIS.Traffic Sent (bits/sec)`
local-only; it is now registered `OPC_STAT_GLOBAL` as well, as two handles of one name, which is how
`eigrp` already carries `EIGRP.Traffic Sent (bits/sec)`. Every router writes the same sample to both,
and the global series is their sum. Verified by `netlab_isis_tests`: with the traffic statistics
switched on, the global series equals the local one on a single writer and equals the sum of the two
local series on a two-router run; checked by removing the registration again, when both assertions
failed.

So IS-IS has exactly two sources of *written* statistics, and neither is the process model's own
interface — which is declared but never registered:

1. **The OMS convergence package**, which IS-IS hands four statistic names to when it registers
   (§18.2). The package owns the registration and the writing; the names are
   `ISIS.Router Convergence Duration` and `ISIS.Router Convergence Activity` (per router) and
   `ISIS.Network Convergence Duration (sec)` and `ISIS.Network Convergence Activity` (global).
   **VERIFIED** `[root.c]` (`convergence_stat_names` / `parent_convergence_stat_names`), and a grep
   for `ISIS.Network Convergence` over the whole standard library finds only `isis.pr.c`.
2. **The node model's statistic promotion**, which names six module statistics on the `isis` module
   and supplies every display property. These are the rows a results file will show. **VERIFIED**
   `ethcoax/ethcoax2_slip8_gtwy_adv.nd.m`:

| promoted name | displayed as | group | mode | draw style | written? |
|---|---|---|---|---|---|
| `isis.Traffic Received (bits/sec)` | `Traffic Received (bits/sec)` | `ISIS Process` | bucket/default total/sum_time | linear | **no** |
| `isis.Traffic Sent (bits/sec)` | `Traffic Sent (bits/sec)` | `ISIS Process` | bucket/default total/sum_time | linear | **no** |
| `isis.Router Convergence Activity` | `Router Convergence Activity` | `ISIS` | normal | square-wave | **yes**, by the package |
| `isis.Router Convergence Duration` | `Router Convergence Duration (sec)` | `ISIS` | normal | discrete | **yes**, same |
| `isis.Traffic Received (bits/sec)` | `Traffic Received (bits/sec)` | `ISIS` | bucket/default total/sum_time | linear | **no** |
| `isis.Traffic Sent (bits/sec)` | `Traffic Sent (bits/sec)` | `ISIS` | bucket/default total/sum_time | linear | **no** |

The **four traffic statistics are promoted but never written** — the module they are promoted from
registers no statistic handle at all, so they produce zero samples in every run. (A global
`ISIS.Traffic Sent (bits/sec)` *is* declared by the process model; this section denied it until
2026-12-17, see the correction above. It is declared and never registered, like the other eight.)

The mode and draw-style columns are properties of the **node model's** promotion, not of the process
model, which is where a port has to put them too: in our tree the equivalent properties belong to the
`results` module's statistic registration, not to `netlab::isis`.

plus the non-statistic report `isis.IS-IS Routing Table` and the attribute `isis.IS-IS Parameters`.

### 18.2 Convergence statistics — when they are written — **VERIFIED** `[root.c]`, `[sys.ex]`, `[conv.h]`

IS-IS registers once, in `isis_proc_init`:

```
convg_handle = oms_routing_convergence_register(
                   OmsC_Protocol_ISIS, node_objid, nil,
                   { "ISIS.Router Convergence Duration", "ISIS.Router Convergence Activity" },
                   { "ISIS.Network Convergence Duration (sec)", "ISIS.Network Convergence Activity" },
                   OPC_STAT_INDEX_NONE)
```

and triggers the package from exactly **two** sites:

1. at the end of every `rte_table_calc_new`, with the **current simulation time**
   (`oms_routing_convergence_event_trigger(..., cur_time, nil)`), i.e. "a route calculation just
   happened";
2. inside `isis_system_lsp_install`, whenever the installed LSP has a sequence number greater than 0,
   with `OmsC_Convergence_Undef_Time`, i.e. "something disturbed the database".

The package then maintains a square wave that is 1 while convergence activity is being seen and 0
otherwise, and writes one discrete sample of the cycle duration each time a cycle closes, both per
router and aggregated across the network. The package's own timing rules (how long a quiet period
must be before a cycle is declared closed) are **UNVERIFIED** — I read its header, not its
implementation. Our port implements the two trigger points exactly and keeps the aggregation rules
in one shared helper so that OSPF, BGP, EIGRP and IS-IS agree.

### 18.3 What our module writes

The four traffic statistics are obviously intended, so our module registers them under the same
names and writes them, but behind a module attribute `write isis traffic stats`, **default
disabled**, so that the default run matches an OPNET reference capture sample-for-sample (zero
samples). This mirrors how the `ip` module handles `IP.Number of Hops` (see `sim/docs/ip.md`). When
enabled: every PDU handed to IP adds its total size in bits to `Traffic Sent` for the node and for
the process, and every accepted PDU adds its size to `Traffic Received`; a rate statistic is written
as a sample followed by a zero at the same time, which is the convention our collector expects.

---

## 19. Deliberate simplifications versus ISO 10589 / RFC 1195 / RFC 5308

Each item says what the standard requires, what OPNET does, and what it costs.

1. **No route leaking, and a free ATT bit.** Level-2 prefixes are never advertised into level 1
   (`Routes Propagation` and the per-protocol `Target Level` are not read), and the "attached"
   indication is set by every level-2-capable router without checking that it can actually reach
   another area. A level-1 area therefore reaches the rest of the world only through a default
   route, which may point at an isolated level-1-2 router. **VERIFIED** §15.1, §15.2.
2. **No LSP ageing, refresh or purge.** `Max Lifetime`, `Refresh Interval` and `Zero Age Lifetime`
   are decoration. A stale LSP is only displaced by a higher sequence number; a dead router's LSP
   stays forever and is removed from the *topology* only because its neighbours stop pointing at it.
   **VERIFIED** preamble fact 3, §11.4.
3. **No three-way handshake and no adjacency-state TLV.** Point-to-point adjacencies come up through
   ISH → IIH (§7.1). There is no `Adjacency Three-Way State`, so a unidirectional point-to-point
   link can bring an adjacency up on the side that can hear, and the resulting one-way graph edge
   (§14.1) is what prevents a black hole, not the protocol.
4. **Narrow vs wide is only three limits.** There is no 24-bit/32-bit encoding difference, no
   extended-reachability TLV type and no sub-TLV; `Both` behaves as `Narrow`. **VERIFIED** §14.3.
5. **No pseudonode purge.** A router that loses a DIS election leaves its old pseudonode LSP in
   every database. Because the routers on the LAN now advertise the *new* pseudonode, the stale one
   has no router pointing at it and contributes nothing to SPF, but it stays in the database, in
   every CSNP, and in the database-size numbers. **VERIFIED** §8.2.
6. **Every router sends periodic CSNPs on a LAN**, not only the DIS. **VERIFIED** §12.7.
7. **No internal/external metric distinction.** The `Metric Type` attribute is unread; an external
   route's cost is always distance-to-advertiser plus the advertised metric, i.e. ISO's "internal"
   behaviour. Route *preference* still distinguishes external from internal (§14.4).
8. **Loopback metric.** A loopback's prefix is advertised with a hard-coded metric of 10 regardless
   of configuration, and the vendor-specific Juniper branch computes 0 into a local variable it then
   does not use. **VERIFIED** `[ls.ex]`.
9. **PSNP header length.** PSNPs are sized with the LSP header constant (21 + id length) instead of
   the PSNP one (11 + id length), making every PSNP 10 bytes larger than the model's own declaration.
   **VERIFIED** §9.2.
10. **`Min Generation Interval` is not applied.** The only LSP-generation damping is the 0.1 s delay
    and the one-pending-event guard, because the function that would have enforced the interval is
    dead code. **VERIFIED** §13.6.
11. **No authentication at all.** Area, domain and per-interface, per-level passwords are
    configurable and are neither inserted nor checked, and no TLV carries them, so PDU sizes do not
    change either. **VERIFIED** §16, grep.
12. **No hello padding.** `Hello Padding` is parsed into an option bit that nothing tests, so IIHs
    are never padded to the MTU and the MTU-mismatch detection that padding exists for does not
    happen. **VERIFIED** §2.4.
13. **No overload bit.** `ISISC_LSP_DATABASE_OVERLOAD` is never set or read; the three startup
    overload attributes do nothing. A port that wants the behaviour must add it (set the bit; skip
    the overloaded router as a transit vertex in SPF while still using its own prefixes).
14. **No LSP fragmentation and no `Max Size`.** Each router has exactly one LSP per level, LSP
    number 0, however many TLV entries it needs; a CSNP likewise is a single PDU listing the whole
    database. **VERIFIED** §3.3, §12.5.
15. **No mesh groups, no LSP pacing, no fast flood.** `Mesh Group`, `LSP Interval`,
    `Retransmit Throttle Interval` and `Fastflood Threshold` are all unread, so flooding is
    unthrottled.
16. **No address summarisation, no prefix priority, no iSPF, no NSF, no dynamic hostname, no LDP
    synchronisation, no redistribution limit, no route filters, no routing policies.** All
    configurable, none implemented. **VERIFIED** §16.
17. **IS-IS over IP.** The protocol rides IPv4 directed broadcasts instead of a link-layer
    encapsulation, so an IS-IS adjacency needs a working IPv4 subnet, the PDU is charged an IPv4
    header, and an IPv6-only IS-IS interface cannot actually send (§10.2). **VERIFIED** §10.2.
18. **One IS-IS process per node.** The attribute tree allows several; the code reads row 0 only.
    **VERIFIED** §16.
19. **Sequence numbers start at 0**, which collides with the model's own "placeholder" marker
    (§11.3).
20. **The DIS hello interval is derived, not configurable** (hello ÷ multiplier), and the DIS's
    advertised hold time therefore collapses to one hello interval (§16.2).
21. **LSPs and sequence-number PDUs are accepted without an adjacency.** ISO 10589 processes them
    only on a circuit with an adjacency in the matching state; OPNET handles them in the interface
    FSM, so any interface that is not `Down` accepts them from anyone whose PDU header passes the
    check (§5.7). The database can therefore synchronise before the hello protocol has, and a
    router that has lost every adjacency on a circuit still accepts LSPs on it. **VERIFIED** §5.7.

---

## 20. Log messages and traces

### 20.1 Log handles — **VERIFIED** `[log.ex]`

Seven handles, created once, each `(category, "IS-IS", subclass, limit)`:

| variable | category | subclass | limit attribute |
|---|---|---|---|
| `isis_prot_error_loghndl` | `OpC_Log_Category_Protocol` | `Protocol_Error` | `ISISC_PROTO_LOG_LIMIT` |
| `isis_prot_warning_loghndl` | `OpC_Log_Category_Protocol` | `Protocol_Warning` | `ISISC_PROTO_LOG_LIMIT` |
| `isis_config_error_loghndl` | `OpC_Log_Category_Configuration` | `Model_Configuration_Error` | `ISISC_CONF_LOG_LIMIT` |
| `isis_config_warning_loghndl` | `OpC_Log_Category_Configuration` | `Model_Configuration_Warning` | `ISISC_CONF_LOG_LIMIT` |
| `isis_kp_error_loghndl` | `OpC_Log_Category_Lowlevel` | `KP_Invocation_Error` | `ISISC_LOW_LEV_LOG_LIMIT` |
| `isis_results_warn_loghndl` | `OpC_Log_Category_Results` | `Unexpected_Results` | `ISISC_RESULTS_LOG_LIMIT` |
| `isis_packet_discard_loghndl` | `OpC_Log_Category_Results` | `Packet_Discards` | `ISISC_RESULTS_LOG_LIMIT` |

Of the seven, only **three** are ever written to: configuration error, configuration warning and
packet discards. (`isis_prot_error_loghndl`, `isis_prot_warning_loghndl`, `isis_kp_error_loghndl`
and `isis_results_warn_loghndl` are created and never used.) **VERIFIED** `[log.ex]` — there are
**eight** `op_prg_log_entry_write` call sites, one per writer function of §20.2, of which **seven
are reachable**: `isisnl_missing_interface_attr_row` is never called from anywhere in the library
(§24.15), so the model emits only the other seven. They use
`isis_config_error_loghndl` ×3 (`no_net_configured`, `invalid_net`,
`nets_with_different_system_id`), `isis_config_warning_loghndl` ×4 (`too_many_nets`,
`misconfigured_interface`, `missing_interface_attr_row`, `intf_metric_too_large`) and
`isis_packet_discard_loghndl` ×1 (`discard_packet`).

### 20.2 The eight writers, seven of them live — **VERIFIED** `[log.ex]`, `[root.c]`

One of the eight, `isisnl_missing_interface_attr_row`, is **defined and never called** in the
reference library (declaration, definition and its own FIN marker are its only three references);
the model skips an interface with no attribute row in silence. Our port calls it (§24.15, open
item 13), so that row of the table describes OUR behaviour, not the reference's.

| function | handle | fired when | the message tells the user |
|---|---|---|---|
| `isisnl_no_net_configured()` | config **error** | zero NET rows | the node name; that IS-IS cannot run; where the attribute is and what a NET must look like |
| `isisnl_invalid_net(net_str)` | config **error** | a NET fails to parse | the offending string, the node name, that the NET is ignored, and the format rules |
| `isisnl_too_many_nets(num, max)` | config **warning** | more NETs than `Maximum Area Addresses` | the node, both counts, that only the first `max` are used, and the two ways to fix it |
| `isisnl_nets_with_different_system_id(net1, net2, len)` | config **error** | two NETs disagree on the system id | the node, both NETs, the system-id length in hex characters, and that the first NET's id is used |
| `isisnl_misconfigured_interface(iprmd, idx, circuit_type, system_type)` | config **warning** | an interface whose single-level circuit type is the level the single-level system does not run (either crossed combination, §15.1) | the interface and the two incompatible levels |
| `isisnl_missing_interface_attr_row(iprmd, idx)` | config **warning** | **defined, never called in the model** — our port calls it when a non-loopback interface runs IS-IS and has no `Interface Information` row (§24.15, §24.16: a loopback needs no row) | the interface |
| `isisnl_intf_metric_too_large(idx, level, configured, max)` | config **warning** | a configured interface metric exceeds the level's link limit | the interface, the level, the configured and the maximum metric (the level-2 call site passes level 1's values — §14.3) |
| `isisnl_discard_packet(header, node_name, reason)` | **packet discard** | the PDU header check fails (§9.2), or a PDU arrives on an interface in `Down` (§5.2). A third call site, "a PDU arrived from a neighbour in `Initializing`", is unreachable (§5.7) | the node, the decoded PDU header and the reason string |

Our port keeps the same eight message *writers*, the same categories and subclasses, and the same
default limit of 25 per category, writing them through `op_prg_log_entry_write` into the network
log. Seven of them match the reference run message for message; the eighth,
`isisnl_missing_interface_attr_row`, is one the reference never emits and we do (§24.15).

### 20.3 Unconditional diagnostics a port should **not** copy — **VERIFIED** `[ls.ex]`, `[root.c]`

* `isis_ls_satisfy_hold_and_exec` contains two `printf`s that are **not** behind a trace guard — but
  the function is dead (§13.6), so they never run.
* `dummyfunc` / `intfdummyfunc` exist in `isis.pr.c` and `isis_interface_fsm.pr.c` and print state
  to stdout; they are never called.
* Exactly **two** diagnostics in the live code are unconditional, i.e. not behind any `LTRACE_*`
  guard, and both are reachable: `isis_interface_ish_pdu_rcvd`'s `op_prg_odb_print_minor` when it
  finds more than one neighbour on a point-to-point interface (§7.1), and `isis_ls_lsp_pdu_rcvd`'s
  `op_prg_odb_print_major` for the case where a router receives its own LSP but holds no copy of it
  (§12.3, case A).
  Our port routes those two to the network log at the same severities.
* `isis_message_process`'s two `op_prg_odb_print_major` calls — the IIH area/level rejection and the
  PDU-level-versus-interface-level mismatch — are **not** unconditional: both sit inside
  `if (LTRACE_ISIS_LEVEL_1 || LTRACE_ISIS_LEVEL_2)`. An earlier draft of this section listed the
  level-mismatch one as unconditional; it is not. **VERIFIED** `[root.c]`.

### 20.4 Trace keys — **VERIFIED** `[const.h]`

`op_prg_odb_ltrace_active` keys, every one of which is also implied by the umbrella key `isis`:
`isis_intf_fsm`, `isis_level_1`, `isis_level_2`, `isis_ls_database`, `isis_ls_database_detail`,
`isis_message`, `isis_message_detail`, `isis_nbr_fsm`, `isis_prog_flow`, `isis_rte_calc`,
`isis_rte_table`, `isis_start`, `isis_system`, `isis_te`, `isis_te_graph`, `isis_timers`,
`isis_mt_message`; plus `isis_pdu_csnp`, `isis_pdu_psnp`, `isis_pdu_iih`, `isis_pdu_lsp` and
`isis_summary`, which the header itself marks as unused, and the two ad-hoc keys
`isis_graph_debug`, `isis_djk` and `per_prefix_distance` used directly in the sources.

In our engine `op_prg_odb_ltrace_active` is always false (there is no interactive debugger), so all
of these are compile-time-dead; we keep the key names in a `trace` enum so the same diagnostics can
be switched on from the CLI.

---

## 21. How this plugs into the existing NetLab modules; missing `op_*` KPs

### 21.1 Where the module lives

`sim/modules/isis`, library `netlab_isis`, namespace `netlab::isis`, three process models registered
by `register_models(Network&)`:

| model name | class | spec section |
|---|---|---|
| `isis` | `Isis` | §4 |
| `isis_interface_fsm` | `IsisInterfaceFsm` | §5 |
| `isis_neighbor_fsm` | `IsisNeighborFsm` | §6 |

plus the packet format `isis_pdu` (§9.1) and the ICI format `isis_pkt_rcvd` (§10.1, registered for
fidelity and unused). Everything that is not a process is free functions and plain data over a
per-node `System` struct, exactly as OPNET keeps it in its `.ex.c` files and as the `ip` module keeps
its forwarding pipeline in `netlab::ip::fwd`.

### 21.2 Node layout (`sim/docs/netmodel.md`, `sim/docs/ip.md`)

The node gains one processor module running `isis`, with **one** bidirectional stream pair to
`ip_encap` — in the OPNET gateway node model those two streams are named `isis_to_ip_encap`
(`src stream` 0 on the `isis` side, `dest stream` 2 on the `ip_encap` side) and `ip_encap_to_isis`
(`src stream` 7 → `dest stream` 0). **VERIFIED** `ethcoax/ethcoax2_slip8_gtwy_adv.nd.m`. Our node
builder uses the same single-pair shape; the actual indices come from the streams' own
`src stream` / `dest stream` attributes, which is how both `ip_encap` and `isis_sv_init` discover
them (§1.2), so no index is hard-coded.

`ip_encap` finds the module through the process registry: `isis` registers
`protocol = "isis"` and `module ID`, which is exactly the discovery contract `sim/docs/ip.md`
describes for `ip_encap`'s neighbour scan.

### 21.3 Start-up handshake (`sim/docs/ip.md`, "What the wave-4 routing protocols use")

Our `ip_dispatch` already sends a remote interrupt to the process registered under the protocol's
name — `isis` is in its list — with **code 0** meaning "operate" and **code 1** meaning "the table
will be imported, stall". That maps one-to-one onto OPNET's `IP_NOTIFICATION` (remote, code 0) and
`IMPORT_TABLE` (remote, code `IP_IMPORT_TABLE`), so §4's state table needs no change: our code 1 is
the `IMPORT_TABLE` condition and our code 0 is `IP_NOTIFICATION`. `ip_dispatch` wakes IS-IS for any
node where some interface sets the IS-IS bit of `Routing Protocol(s)`, highest bit first, which is
the order IS-IS already sits at the top of.

### 21.4 The IP interface table and route installation

| OPNET | ours (`sim/modules/ip/include/netlab/ip/routing_api.hpp`) |
|---|---|
| `oms_pr_process_discover(node, {"protocol","ip"})` then `module data` / `ip route table` pointers | `RouteApi::attach(node)` |
| `inet_rte_num_interfaces_get`, `inet_rte_intf_tbl_access` | `RouteApi::interfaces()` |
| `ip_interface_routing_protocols_contains(..., IpC_Rte_Isis)`, `ip_rte_intf_status_get`, `ip_rte_intf_is_loopback`, `ip_rte_intf_is_unconnected` | the same predicates on our `Iface` |
| `ip_rte_intf_num_secondary_addresses_get` / `..._secondary_addr_range_get` | our `Iface`'s address list (index −1 = primary, as in OPNET) |
| `ip_rte_intf_conn_link_objid_get` | our `Iface`'s link handle |
| `isis_route_install` registered as `IpT_Rte_Info::inet_install_proc`, plus `isis_system_route_add/_delete/_update` | `RouteApi::install(RouteSpec)`, `withdraw(prefix, proto, source_id)`, `withdraw_next_hop(...)`, `set_install_hook(proto, source_id, hook)` |
| `Ip_Cmn_Rte_Table_Install_Routing_Proc(table, isis_unique_proc_id, self)` | implicit in `install()`'s owner identity; `source_id` is **0**, because only one IS-IS process per node exists (§19.18) |
| `Administrative Weight` (115) | the `RouteSpec`'s administrative distance |
| the `EXT_ROUTE` process interrupt plus `IpT_Redist_Ici_Info` | `RouteApi::set_redistribution_sink(proto, source_id, sink)`, which delivers every ADD / UPDATE / WITHDRAW the FIB makes; the sink feeds `ext_route_lptr` and then posts the LS change of code 11 |
| `OPC_INTRPT_FAIL` / `OPC_INTRPT_RECOVER` on the node and on links | `RouteApi::subscribe_events(module)` with observer codes −9001…−9004 and `last_event()`; `set_link_state(iface, up)` from inside the node. `sim/docs/netmodel.md` §9 records that the kernel does not model link failure and never sets node failure, so the IP observer is the only source |
| `op_ima_obj_attr_get(node, "condition")` | the node-failed flag our `ip` module maintains |
| `ip_rte_support_per_prefix_admin_weights_parse` | **to be added** to `routing_api.hpp`: a per-prefix administrative-distance table shared by the routing protocols |
| `ip_rte_map_callbacks_register`, `ip_rte_rpl_callbacks_register`, `ip_rte_print_proc_register`, `Ip_Rte_Policy_Info_Get` | **out of scope** for the port: route maps and route policies have no effect on the simulation for IS-IS except through the redistribution metric, so our redistribution reads the metric and ignores the policy label, with a log line when one is configured |
| `ip_te_significant_change_notify_register`, `cspf_*`, `ip_te_support` | **out of scope**: the TE and delay graphs (`IsisC_TE_Metric`, `IsisC_Delay`) and the `SIG_CHANGE` path are not ported; the `SIG_CHANGE` transition exists and logs |
| `ip_rte_proto_intf_attr_objid_table_build` | our config helper maps `Interface Information` rows to interface indices by name before the run, the way `sim/modules/ip/config.hpp` already does for IP's own tables |

Sending a PDU is the mechanism `sim/docs/ip.md` already documents: set `out_intf_index` in the
`ip_encap_req_v4` ICI and IP bypasses the lookup, takes the destination as the next hop and sets the
broadcast flag because the destination **is** that interface's broadcast address. §10.2's cached-ICI
trick is not reproduced: we build the ICI per send, which is observably identical and avoids a
shared mutable object across partitions.

On the receive side our indication ICI carries the receiving **interface index** rather than its
address, so `isis_system_intf_ptr_from_ip_addr` becomes an index lookup. This is a deliberate
improvement: it is O(1) instead of O(interfaces), and it behaves differently from OPNET only when
two interfaces of one node share an IP address, which is a misconfiguration IP already rejects.

### 21.5 Process engine requirements (`sim/docs/process.md`)

Nothing new in the FSM engine itself; the three features IS-IS leans on are all present:

* **nested synchronous invocation** of a dynamic child with an argument block
  (`op_pro_invoke` + `op_pro_argmem_access`), including invocation from inside another child's
  executive (root → interface → neighbour, three deep);
* **self-destruction from inside an enter executive** (`op_pro_destroy` deferred until the
  invocation unwinds) — §6.6;
* **forced sends** (`op_pk_send_forced`) so that the IP layer runs nested inside the IS-IS event.

Determinism notes specific to IS-IS: the neighbour list order decides nothing (the DIS election is a
strict improvement test, §8.1) but the **LSP database order** decides the CSNP range and the merge
walk, so the database must stay sorted by LSP id with a total order over the id bytes; the route
table must stay sorted by prefix; and the SPF's equal-cost next-hop set must be produced in a
deterministic order, which means the graph package must iterate vertices and edges in insertion
order and never in pointer or hash order.

### 21.6 `op_*` KPs the process module does not have yet

Measured against `sim/docs/process-kp-coverage.md`, IS-IS uses **70** distinct `op_*` KPs (the
distinct `op_*` identifiers in its seventeen `.c` files, minus the fifteen `op_isis*` names that are
the generated process-model entry points rather than KPs). Three of the seventy are
**unimplemented** today and must be added:

| KP | status today | why IS-IS needs it | what we will do |
|---|---|---|---|
| `op_prg_pmo_define` | unimplemented (431 model call sites) | every IS-IS object (PDU, header, each PDU variant, TLV, neighbour, interface, interface FSM, route entry, next hop, LSP entry, graph node) is allocated from a named pool | implement as a typed arena keyed by a `Pmohandle`; the handle must be stable and the allocation **zero-initialised**, because the model relies on a fresh `IsisT_Level_Control` having `next_lsp_seq_num == 0` and a fresh `IsisT_Neighbor` having a null LAN id |
| `op_prg_pmo_alloc` | unimplemented (620 call sites) | as above | as above; `op_prg_mem_free` must accept pool-allocated blocks, which the model does rely on |
| `op_pk_format_print_proc_set` | unimplemented (72 call sites) | `isis_pdu_support_pkg_init` installs the PDU print procedure on the `isis_pdu` format | implement as a per-format callback used only by `op_pk_print`; no effect on results |

Two more are **adaptations that are not good enough** for IS-IS and need a new, explicit form:

| need | today | to add |
|---|---|---|
| a packet field holding an opaque owned object with a copy procedure, a destroy procedure and an explicit size (`op_pk_nfd_set(pk, "PDU Fields", pdu, isis_pdu_copy, isis_pdu_destroy, pdu_len)`) | `op_pk_nfd_set_ptr` stores a bare pointer in an unsigned field, with no copy or destroy and no size | `op_pk_nfd_set_struct(pk, field, value, copy_proc, destroy_proc, size_bytes)` and the matching access, so that `op_pk_copy` deep-copies the PDU and `op_pk_destroy` destroys it — IS-IS depends on both (§4.5 relies on the packet's destruction destroying the PDU, and §12.2 on the copy being independent) |
| a packet field declared with size 0 that never contributes to the packet size (`Type`) | the format loader has no notion of a zero-size informational field | allow a 0-bit field in a `packet` format and assert that `op_pk_total_size_get` ignores it |

Everything else IS-IS touches is already implemented or adapted: `op_intrpt_*` (type, code, strm,
ici, source, schedule_self / _process / _call, disable, enable), `op_ev_valid / _pending / _cancel`,
`op_pk_create_fmt / _get / _destroy / _format / _bulk_size_set / _nfd_access / _ici_get /
_send_forced`, `op_ici_create / _attr_get / _attr_set / _install / _destroy / _format`,
`op_prg_list_*`, `op_prg_mem_alloc / _free / _copy`, `op_prg_log_handle_create / _entry_write`,
`op_prg_odb_*`, `op_pro_create / _invoke / _invoker / _self / _destroy / _destroy_options /
_argmem_access`, `op_ima_obj_attr_get / _get_int32 / _get_str`, `op_ima_sim_attr_exists / _get`,
`op_topo_parent / _child / _child_count / _assoc / _assoc_count`, `op_id_self / _id_to_type`,
`op_sim_time / _end`, `op_dist_uniform`.

### 21.7 Support packages that do not exist yet

These are **not** `op_*` KPs; they are model-support libraries that IS-IS depends on and that no
NetLab module provides today. They are the real work of the port.

1. **A graph and Dijkstra package** (`prg_graph_*`, `prg_djk_*`, `prg_vector_*`). Required surface,
   from the call sites in §14: create/destroy a named graph; insert a vertex with a typed client
   state; look a vertex up by (node kind, key); insert a **simplex** edge with a client state; set
   edge weights; `prg_djk_graph_init`; register a "consider" callback that can veto a candidate
   shorter path; `prg_djk_single_source_compute(root)`; `prg_djk_path_cost_get(root, v)`;
   `prg_djk_next_hops_get(root, v)` returning **all** equal-cost first edges;
   `prg_djk_path_get(root, v)` returning every equal-cost path (diagnostics only);
   `prg_djk_graph_cache_disable`; a graph-level client-state slot. It must be deterministic
   (insertion-order iteration, a total order on ties) and reusable by OSPF and EIGRP. We put it in
   `sim/modules/core` as `netlab::core::graph` rather than inside `isis`.
2. **A routing-convergence package** (`oms_routing_convergence`): register per (protocol, node) with
   two local and two global statistic names, trigger with an optional time, maintain the square wave
   and emit the duration samples. Shared by OSPF, RIP, BGP, EIGRP and IS-IS, so it belongs in
   `results` or `core`, not in `isis`.
3. **A distribution-from-string loader**: already present as our `op_dist_load_from_string`
   (`process-kp-coverage.md` lists it as an addition), which covers `Start Time`'s
   `constant (0.0)` grammar.
4. **A process registry**: present as `op_pro_registry_register / _attr_set / _attr_get /
   _discover`, our names for OPNET's `oms_pr_*`.
5. **OT ("Operational Transforms") report export** (`isis_ot_support.ex.c`, `oms_ot_support`,
   `ip_ot_support`): the `IS-IS Routing Table` report. Out of scope; `isis_rte_table_to_ot_export`
   becomes a no-op and the report is produced by our own `results` module instead.

### 21.8 Documentation to update when the module lands

`sim/docs/isis.md` (the module's own notes, deviations and open items, the way `sim/docs/ip.md` and
`tcp.md` do it), `sim/docs/process-kp-coverage.md` (the three KPs above move to *implemented*, the
model-use counts gain the IS-IS call sites), and `sim/docs/ip.md`'s "What the wave-4 routing
protocols use" list gains the per-prefix administrative-distance entry point.

---

## 22. Acceptance tests

Unless a test says otherwise: all attributes at their defaults (§16), every link with **zero**
propagation delay and infinite bandwidth, every node started at the same time, one IS-IS process per
node, IPv4 only, NET `49.0001.<sysid>.00` with a 6-byte system id, and `Metric Style` left at its
default (**Wide**). "Cost" means the value in the IS-IS route table; the IP table shows the same
prefix with administrative distance **115**.

**T-1 Start time.** `Start Time` default: IS-IS becomes active at exactly **t = 10.000 s** on every
node (the configured `constant (0.0)` is floored by `ISISC_DEFAULT_START_TIME`). With
`Start Time = constant (7.5)` it is still **10.000**; with `constant (25.0)` it is **25.000**.

**T-2 Point-to-point bring-up.** Two routers A–B over one point-to-point link, level-1, same area.
Event times: first ISH from each at **10.000**; the neighbour object exists and the first P2P IIH
goes out at **10.000**; both adjacencies reach `Up` at **10.000**; the first CSNP and the first PSNP
tick at **10.000**; each router's own LSP (sequence number **0**) is generated at **10.100**; the
peer's LSP is installed at **10.100**; the first SPF runs at **10.500**. Exactly **1** neighbour
process exists per router (level-1 only).

**T-3 Level-1-2 point-to-point doubling.** The same pair with `System Type = Level-1-2` and
`Circuit Type = Level-1-2`: each router runs **2** interface FSM processes and **2** neighbour
processes on that one link, and each ISH is processed twice (`IsisC_Level_1_2`, §4.5). Both routers
generate **2** LSPs (one per level) at **10.100**. But the **PDU** counts do not double: because the
ISH and point-to-point IIH event handles live on the shared `IsisT_Interface` (§6.2), there is
exactly **1** ISH every 10 s and **1** IIH every 10 s on the wire, not two of each — count them over
[10, 60] and expect **5 ISHs and 5 IIHs per router**, the same as T-2. The CSNP and PSNP timers,
which are per (interface, level), **do** double: **2** CSNPs every 10 s and **2** PSNP ticks every
second per router.

**T-4 Broadcast bring-up and DIS election.** Three routers A (`1111.1111.1111`), B
(`2222.2222.2222`), C (`3333.3333.3333`) on one LAN, level-1, same area, default priority 64.
Event times: first (one-way) IIH from each at **10.000**, so each router has **2** neighbours in
`Initializing` at 10.000; the second IIH at **20.000** carries both neighbours and every adjacency
reaches `Up` at **20.000**; the CSNP and PSNP timers start at **20.000**; the wait timer fires at
**25.000**; after the election **C** is `DIS` and A and B are `DIS-Other`; C's pseudonode LSP is
generated at **25.000**; all three self LSPs at **25.100**; the first SPF at **25.500**.

**T-5 DIS tiebreak and pre-emption.** Same LAN. (a) With all priorities 64 the DIS is the router
with the greatest system id (C). (b) Set A's `Priority.Level-1 = 100`: A becomes DIS. (c) Start A
30 s later than B and C: C is DIS from 25.000; when A's adjacencies come up, the next election
makes **A** the DIS — there is no stickiness and no priority boost (§8.1), so the DIS changes.

**T-6 DIS hello and hold times.** **CORRECTED while implementing — the original prediction below
was wrong.** The `DIS` state's exit executive restores `lan_iih_send_interval = lan_iih_interval`
on *every* event, and `ISIS_MESSAGE_RCVD` is a DIS → DIS self loop (tr_65), so the derived
interval survives only until the first PDU the DIS receives on that circuit. On the LAN of T-4
the DIS therefore sends exactly **one** IIH at the fast rate — the one its `DIS` enter executive
sends at **25.000**, which advertises Holding Time **10** — and is back on the 10 s rate as soon
as A's and B's own elections have sent their IIHs in the same event. Its next IIHs go out at
**28.3333…** (the interval the timer was armed with) and then every **10 s**, each advertising
Holding Time **30**. A and B send IIHs every 10 s and advertise 30 throughout.

So: kill C's interface at t = 40.000 without any notification. C's last IIH went out at
**38.3333…** advertising 30, and A and B declare C dead at **68.3333…**, not 10 s after the last
IIH. Kill A's interface instead and C declares A dead 30 s after A's last IIH, as predicted.

The mechanism, and not only the number, is what the test has to assert: `lan_dis_iih_interval`
is hello ÷ multiplier, entering `DIS` installs it, and the first event in `DIS` takes it away
again. Verified in `[intf.c]` (the `DIS` exit executive and the `FSM_CASE_TRANSIT` for tr_65).

**T-7 Wait interval.** On the LAN of T-4 set `Hello Interval.Level-1 = 4.0`: the wait timer fires at
10.000 + 4.0 × 1.5 = **16.000**, and the DIS hello interval becomes 4/3 = **1.3333… s**.

**T-8 One-way IIH drops the adjacency back.** On the LAN of T-4, after convergence make B stop
listing C in its IS-Neighbours TLV. C's neighbour object for B goes from `Up` to **`Initializing`**
(not `Down`), C's `num_up_neighbors` drops by 1, and a DIS re-election runs at that instant. When it
reaches 0, C's CSNP and PSNP timers are cancelled.

**T-9 Point-to-point ISH replacement.** On the link of T-2, make B's ISHs carry a different system
id from t = 30.000. A destroys its old neighbour and creates a new one at the first such ISH; the
old neighbour's process is destroyed; `num_up_neighbors` ends at 1 again after the new adjacency
comes up. Put a **second** router's ISH on the same point-to-point interface: it is ignored and one
minor diagnostic is written.

**T-10 Area mismatch forces level 2.** Two level-1-2 routers with **different** area ids on one
point-to-point link. Their level-1 adjacency never forms; the level-2 adjacency does. With
`Circuit Type = Level-1-only` on either side, no adjacency reaches `Up` and no packet-discard log
entry is written (the rejection is traced only, §7.3) — but a **neighbour object is still created**
on each side and stays in `Initializing` for the whole run, because the ISH is not an IIH and so
never goes through `isis_interface_iih_pdu_check`, and a neighbour in `Initializing` has no hold
timer (§6.2). Assert all three: zero `Up` adjacencies, exactly **1** neighbour process per router,
and that it is still alive at the end of the run. A **Level-2 LAN IIH** between two different areas
is accepted without any area check.

**T-11 Header check.** Send a PDU whose `id_length` is 4 to a router with `System ID Length = 6`:
it is dropped and exactly **1** `Packet_Discards` log entry is written. `id_length = 0` is read as 6
and is accepted. `max_area_addrs = 0` is read as 3 and is accepted. A **level-2** LSP with
`max_area_addrs = 7` is accepted (level-2 PDUs skip that check); a level-1 LSP with the same value
is dropped.

**T-12 Neighbour-change notification split.** On a broadcast circuit, a neighbour state change posts
exactly one `ISISC_NEIGHBOR_CHANGE_CODE` (23) to the interface FSM and **no** LS-change code to the
root. On a point-to-point circuit it posts exactly one `ISISC_LS_L1_NBR_CHANGE_CODE` (8) — or 9 at
level 2 — to the root and **no** code 23. Count both over the bring-up of T-2 and T-4: in T-2 each
router posts code 8 **once**, on entering `Up`; in T-4 each router posts code 23 **twice** (two
neighbours, one state change each) before the wait timer fires. Creation itself posts nothing,
because `isis_neighbor_create` pre-sets the state the first `state_change` then installs (§6.8) —
the naive counts of two and four are exactly what a port that initialises the state differently will
produce, which is why this test counts them.

**T-12b LSPs without an adjacency.** On the LAN of T-4, inject a syntactically valid level-1 LSP
from a system `4444.4444.4444` with which no router has ever exchanged a hello, at t = 30.000. All
three routers **install** it (database size +1 each) and run an SPF, because PDU processing is gated
on the interface state only (§5.7). Shut A's LAN interface and inject the same LSP: A **discards**
it and writes exactly **1** `Packet_Discards` log entry.

**T-13 Pseudonode LSP.** Two routers A and B on one LAN, B also owning a stub LAN `10.2.0.0/24`,
all metrics 10, B the DIS. A's cost to `10.2.0.0/24` is **20** (10 for A→pseudonode plus 0 for
pseudonode→B plus 10 for B→prefix), because every entry of the pseudonode LSP has metric **0**
(§8.2). The pseudonode LSP's id ends in B's circuit id and `00`, its sequence number starts at
**0**, its bit field has the `DEFAULT_METRIC` bit **clear**, it carries exactly **2** TLVs (MT and
IS-Neighbours) for an IPv4-only LAN, and its IS-Neighbours TLV has **2** entries, B's first. Bring a
third router C up: the next pseudonode LSP has **3** entries and sequence number **1**, and A's cost
to `10.2.0.0/24` is still 20.

**T-14 No pseudonode purge.** On the LAN of T-4, after C has been DIS, raise A's priority so A wins
the next election. C's old pseudonode LSP stays in every database: the level-1 database size does
**not** go down, every subsequent CSNP still lists it, and no LSP with a zero sequence number or a
zero lifetime is ever sent. Routes are nevertheless computed through A's pseudonode only.

**T-15 Everyone sends CSNPs.** On the LAN of T-4, count CSNPs in the window [20.000, 60.000):
**3 per router**, i.e. **9** in total, at 30, 40 and 50. **CORRECTED while implementing:** the
timer does fire at 20.000, but at that moment no router has generated an LSP yet — on a LAN the
first generation is driven by the DIS election at 25.000 — so the entry list is empty and
`isis_ls_snp_pdu_send` sends no PDU at all (§12.5). The chain re-arms either way, so the later
ticks do send. A DIS-only implementation would produce 3 in total.

**T-16 PSNP tick and retransmission.** On the link of T-2, drop every PSNP. A's LSP is generated at
10.100 with SRM set on the point-to-point interface; the PSNP ticks at 10.000 (count 1), 11.000 (2),
12.000 (3), 13.000 (4) and 14.000 (5) and the **first retransmission of that LSP happens at exactly
t = 14.000**, the next at **19.000** and **24.000**. Allow the PSNPs through: B's PSNP at **11.000**
clears A's SRM flag and **no** retransmission ever occurs. On a **broadcast** circuit the SRM flag
is cleared by the flood itself, so no LSP is ever retransmitted there, with or without PSNPs.

**T-17 PDU sizes.** With a 6-byte system id and the 3-byte area id `490001`:

| PDU | expected total packet size |
|---|---|
| P2P ISH | **64 bits** (8 bytes) — `pdu_len` 8, bulk size 0 |
| P2P IIH (IPv4-only interface) | **288 bits** (36 bytes) = header 20 + MT 4 + Area 6 + IP-Interface-Addresses 6 |
| L1 LAN IIH, no neighbours | **424 bits** (53 bytes) = header 27 + MT 4 + Area 6 + IS-Neighbours 5 + IS-IPv6-Neighbours 5 + IP-Interface-Addresses 6 |
| L1 LAN IIH, 2 IPv4 neighbours | **616 bits** (77 bytes) — the IS-Neighbours TLV grows to 1 + 2×(7+5) + 2 = 27 |
| L1 CSNP listing 2 LSPs | **536 bits** (67 bytes) = header 33 + LSP-Entries (2 × (8+8)) + 2 |
| L1 PSNP listing 1 LSP | **360 bits** (45 bytes) — header **27**, not 17, because of the constant defect of §9.2 |
| L1 LSP of a router with one point-to-point neighbour, prefixes `10.0.0.0/30` and `10.1.0.0/24`, two interface addresses | **1104 bits** (138 bytes) = header 27 + MT 4 + Area 6 + IS-Neighbours **67** + IP-Internal-Reachability 18 + IP-Interface-Addresses 10 + TE-Router-ID 6 |

The LSP row has two traps in it. First, its single IS-Neighbours entry is charged
`1 + (7 + 55) + 2 = 65` value bytes (plus 2 for the TLV's own type and length, so 67), **not**
`1 + (7 + 5) + 2 = 15`, because every point-to-point IPv4 neighbour entry in a generated LSP carries
a TE sub-TLV unconditionally (§13.3). A port that reads §9.4's formula without §13.3's "always" will
compute 88 bytes and be 50 bytes short on every point-to-point LSP; this row exists to catch that.
Second, its reachability entries cost `4 + ⌊prefix bits / 8⌋` bytes each — 7 for a /24 **and** 7
for a /30, because `ip_smask_length_count` returns the number of leading one bits of the mask and the
division truncates. **VERIFIED** `ip/ip_addr_v4.ex.c` (`ip_smask_length_count` sums a per-byte
leading-ones table) and `include/ip_addr_v4.h` (its declaration and the
`inet_smask_from_ipv4_smask_create` macro that treats the result as a prefix length).

**T-18 Sequence numbers.** In T-2, OPNET's first LSP from each router carries sequence number **0**
and the second carries **1**. Our implementation starts at **1** to keep sequence 0 reserved for the
database placeholder (§11.3): the test asserts our numbering and records OPNET's in a comment, and a
reference capture must show the one-off difference and nothing else.

**T-19 No ageing.** Run T-2 for 3600 s with no topology change after 10.5 s. Each router generates
exactly **1** LSP per level for the whole run (no refresh), every LSP's Remaining Lifetime field is
**0** in every PDU, and the database size never changes. Then fail B's node at t = 1000: A's
database still holds B's LSP at t = 3600, but A has **0** routes through B from the first SPF after
its own LSP stops listing B.

**T-20 LSP generation damping.** Flap a point-to-point link at 0.05 s intervals for 1 s: the number
of LSPs A generates equals the number of 0.1 s windows in which at least one flap happened — at most
**10** — not 1 (which `Min Generation Interval = 5 s` would give if it were applied, §13.6). Flap
once every 0.2 s for 2 s: **10** LSPs.

**T-21 Default route into a level-1 area.** Three routers: L1 (level-1 only) — L12 (level-1-2) — L2
(level-2 only), two point-to-point links, L1 and L12 sharing area `490001`, L12 and L2 using area
`490002` on their link. L1 installs `0.0.0.0/0` with cost **10** (the distance to L12) and type
`IsisC_Rte_L1_Internal`. L12 installs **no** default route (the test is `system_type == Level_1`
exactly). Add a second level-1-2 router L12b at the same distance: L1's default route has **2**
equal-cost next hops. Disconnect L12's level-2 side entirely: L1 **still** installs the default
route towards L12, because the attached indication is unconditional (§15.2).

**T-22 No route leaking.** In the topology of T-21, give L2 a stub `10.9.0.0/24`. L12 learns it as a
level-2 internal route; L1 does **not** learn the prefix at all (only the default route). Setting
`Routes Propagation.Propagate From = Level 2 to 1` changes nothing.

**T-23 Level-1 prefixes into level 2.** In T-21, give L1 a stub `10.1.0.0/24` with metric 10. After
convergence L12's **level-2** LSP carries an IP Internal Reachability entry for `10.1.0.0/24` with
metric **20** (L12's level-1 cost to it: 10 across the link + 10 for the stub interface), and L2's
cost to `10.1.0.0/24` is **30** (10 to L12 + 20). L12's level-2 LSP does **not** carry the
L1/L12 link's own subnet, because that circuit is level-1-2 and the test of §13.3 excludes it.

**T-24 Narrow metrics.** A chain of 17 routers, all level-1 in one area, `Metric Style` = **Narrow**
at both levels, every interface metric **63**, every router owning one stub /24 with metric 63.
R1's cost to R16's stub is **1008** (15 × 63 + 63) and the route is installed; R1's cost to R17's
stub would be **1071**, which exceeds `ISISC_MAX_PATH_METRIC_NARROW` = 1023, so **no** route to
R17's stub exists. With `Metric Style = Wide` both routes exist, with costs 1008 and 1071. With
`Metric Style = Both` the behaviour is identical to **Narrow** (§14.3).

**T-25 Metric clamping and its log.** Configure `Metrics.Level-1 = 100` with `Metric Style` =
Narrow: the metric used is **63**, and exactly **1** configuration-warning log entry is written.
With `Metric Style` = Wide, 100 is used and **no** entry is written. Configure
`Metrics.Level-1 = 20000000` with Wide: the metric used is **16 777 215** and one entry is written.

**T-26 Route preference.** Build a topology in which the same prefix is reachable as a level-1
internal route with cost 100 and as a level-2 internal route with cost 10. The IS-IS table holds the
**level-1** entry with cost 100 (type 1 beats type 2 regardless of cost, §14.4). Make it reachable as
a level-2 internal route with cost 10 and as an external route with cost 1: the **level-2** entry
wins. Make two level-2 internal paths of cost 10 each: one entry with **2** next hops.

**T-27 External routes.** Redistribute 5 static routes into IS-IS on a level-2 router with
`Default Metric = 20`: its level-2 LSP carries an IP External Reachability TLV with **5** entries,
each metric **20**. A peer 10 away installs all 5 with cost **30** and type `IsisC_Rte_External`.
The TLV's **modelled length is left as an open number**: OPNET computes it with the IP-internal
setter over structures that are not layout-compatible with it (§9.4), so the value it produces is
not predictable from the sources. Our port charges `Σ (4 + prefix_length/8) + 2`, which for five
/24s is `5 × 7 + 2 = 37` bytes; the test asserts **our** number and records that the OPNET number
has to come from a reference capture before the two can be compared. Withdraw one static route: the next LSP carries
**4** entries and the peer's route count drops to 4. With `Redistribution = Disabled` the TLV is
absent entirely (it is only created when the route count is greater than 0).

**T-28 Attributes with no effect.** For each of `Overload Bit = Enabled`,
`Authentication.Area Password = "secret"`, `Hello Padding = Disabled`, `Sticky DR = Enabled`,
`Max Lifetime = 60`, `Refresh Interval = 30`, `Max Size = 512`, `Mesh Group = Blocked`,
`LSP Interval = 1`, `Multipath Routes Threshold = 1` and `Target Level = Level-1-2`: the run must
produce a **byte-identical** PDU trace and an identical route table to the default run. The LSP bit
field is **1** for a level-1-only router, **10** for level-2-only and **11** for level-1-2, in every
case.

**T-29 Statistics.** Over T-4, `ISIS.Traffic Sent (bits/sec)` and `ISIS.Traffic Received (bits/sec)`
(both the `ISIS` and the `ISIS Process` variants) have **0** samples, matching OPNET; with
`write isis traffic stats` enabled, the sent-bit total per router over [10, 60] equals the sum of the
total sizes of the PDUs counted in T-15/T-17. `ISIS.Router Convergence Activity` is a square wave
that is 1 from the first LSP install and returns to 0 after the last route calculation;
`ISIS.Router Convergence Duration` has at least **1** sample per router.

**T-30 Node and link failure.** In T-4, fail router C's node at t = 100: every interface FSM of C
goes to `Down`, every neighbour of C is killed, and all IS-IS routes are deleted from C's IP table in
the same event. A and B detect it after **10 s** (C was the DIS, T-6), re-elect at that instant, and
their next SPF removes every route whose path used C. Recover C at t = 200: the adjacencies come up
within one hello interval and the route tables return to their pre-failure contents exactly.

**T-31 Interface down while DIS.** In T-4, shut C's LAN interface. C's FSM runs
`isis_interface_fsm_down`: the LAN IIH, wait, CSNP and PSNP timers are all cancelled, both neighbour
processes are destroyed, and `num_up_neighbors` is 0. Bring it back up: C re-enters `Waiting`, not
`DIS`, and the wait timer runs again — the first DIS election after recovery is **15 s** after the
interface comes up.

**T-32 Loopback.** Give A a loopback interface running IS-IS. A's LSP advertises the loopback's
address with metric **10** regardless of any configured metric, no interface FSM is created for it,
and no IIH is ever sent on it.

**T-33 Simulation efficiency.** With `Isis_Sim_Efficiency` enabled and `Isis_Stop_Time = 100`:
**CORRECTED twice while implementing.** The efficiency check is the **outer** condition of each
periodic chain — `if (check(interval)) { if (handle free) { send; re-arm; } }` — so when it fails
the PDU is **not sent either**, and the chain stops one whole interval before the stop time, not
at it. On a **point-to-point** circuit the last ISH, the last IIH and the last CSNP therefore go
out at **80.000**, not 90.000. On a **LAN** the phase is different as well, because entering
`DIS` or `DIS-Other` cancels and re-arms the LAN IIH timer (§5.6): a DIS-Other router's chain is
10, 20, 25, 35, … 85 and ends at **85.000**. The PSNP tick keeps running to the end of the run in
every case, because it has no efficiency guard at all. What holds in general is that nothing goes
out within one interval of the stop time.

**T-34 Determinism.** Every test above produces bit-identical statistics, route tables and PDU
traces for 1, 2, 4 and 8 threads and for 1, 2 and 4 partitions with the same seed. IS-IS draws no
randomness at all except through `Start Time` when it is a non-constant distribution, which must come
from the node's own RNG stream.

**T-35 OPNET comparison (multi-seed, aggregate).** Against the reference simulator, 20 seeds each:
(a) the T-4 LAN — compare the DIS identity, the four event times (20.000 / 25.000 / 25.100 / 25.500),
the per-router PDU counts and the LSP sizes exactly, since nothing here is random; (b) a 20-node
random topology with a link failure at t = 300 — compare the convergence-duration distribution and
the final route tables; the route tables must be identical and the convergence durations must agree
within 5 %; (c) T-24's chain at both metric styles — the set of reachable prefixes must be identical.

### 22.x Regression cases added by the wave-4 review

Each of these exists because a defect got past T-1..T-34, and each states the behaviour the
reference sources show rather than a prediction.

**T-36 A router whose only circuit fails.** One point-to-point interface, no stub. Before the
failure it holds the peer's prefixes; after it, the SPF runs again having installed *nothing*, and
both the IS-IS route table and the node's IS-IS FIB rows must be **empty** (§24.20).

**T-37 A level-1-2 router loses its level-2 link.** R1(L1, area 49.0001) — R2(L1-2, 49.0001)
=L2= R3(L1-2, 49.0002) — R4(L1, 49.0002), the level-2 link failed at both ends at t = 60. At
t = 120 R2 must hold exactly the three area-1 prefixes, and `10.3.0.0/24`, `10.4.0.0/24`,
`10.0.34.0/30` and `10.0.23.0/30` must be gone from its table and its FIB (§24.20).

**T-38 A redundant INTERFACE_UP.** The cable is replaced while the node is still failed and the
node is then recovered (T-38); a recovery with no preceding failure (T-38b); a link recovery for a
broadcast circuit that never failed (T-38c). In every case the circuit must still be in its steady
state, the adjacency must be up and the route must be there, with no run error (§24.19).

**T-39 An out-of-range Holding Time.** An injected two-way LAN IIH with Holding Time 65535,
9 223 372 and 4 294 967 295 must each bring the neighbour up with a hold timer armed at
`t + 65535`; T-39b asserts the decoder's clamp directly (§24.21).

**T-40 An out-of-range Retransmit Interval.** `Timers.Retransmit Interval` of 1e9 is clamped to
65535 and the tick counter counts up without overflow and without wrapping (§24.21).

**T-41 Area ids of different lengths.** Two routers in areas `49` and `49.0001` form a level-1
adjacency, share one level-1 database (two LSPs each) and route to each other's stubs at cost 20
(§3.4).

**T-42 Malformed LSP ids off the wire.** Five CSNPs each advertising an empty LSP id leave the
database at its two entries and produce five packet discards; a CSNP carrying one malformed and
one well-formed entry materialises exactly one placeholder; an LSP whose own id is one byte short
is discarded and evicts nothing (§24.21).

**T-43 A point-to-point MT mismatch.** An injected IPv6-only point-to-point IIH kills the
adjacency; the neighbour entry stays in the list in `Down` with `num_up_neighbors == 0`, the
circuit stays in `Point-to-Point`, and the peer's later hellos change nothing. This pins the
model's own asymmetry rather than correcting it (§24.22).

---

## 23. What I could not verify, and why

Resolved during the write-up, kept for traceability: who posts `ISISC_NEIGHBOR_CHANGE_CODE` (it is
`isis_neighbor_fsm_state_change`, §6.8); what applies the LSP hold time (nothing — the wrapper is
dead code, §13.6); how a level-1-2 router gets its level-1 routes into its level-2 LSP (a direct
synchronous call at the end of `rte_table_calc_new`, §13.7); and what
`isis_interface_fsm_message_received` does — it handles LSPs and SNPs itself, at the interface
level, with no adjacency check, which makes three pieces of the neighbour FSM dead code (§5.7).

Resolved during the fact-check pass that followed, each of which had been asserted wrongly or left
open before: `ISISC_DEFAULT_ID_LEN` is a **prefix** comparison over the shorter of two ids, not a
whole-id comparison (§3.1), and that is what makes the LAN-id-to-pseudonode-LSP lookup of §14.1 work
and what makes §12.3's "from us" test catch our own pseudonode LSPs; the LSP database is ordered by
id **length** first (§11.1); `isis_start_processing`'s ordering, which also shows that a node failed
at the start time never starts IS-IS at all (§4.1); the hold timer's single call site, so that a
neighbour stuck in `Initializing` never times out (§6.2); that creating a neighbour notifies nobody
(§6.8); that `TE_enabled` is hard-coded true, so every point-to-point IPv4 neighbour entry in an LSP
carries a TE sub-TLV and costs 50 bytes more than §9.4's base formula (§13.3, T-17); that
`isis.pr.m` declares **no** statistics and every statistic property comes from the node model
(§18.1); and the `EXT_ROUTE` scheduling site and its `ip_ext_route` format check (§15.4).

Also resolved: the pseudonode LSP's exact contents (§8.2, every entry's metric is 0);
`isis_system_nh_psn_resolve`'s multi-exit behaviour (§14.2, two equal-cost exits yield two next
hops); and the unit of `ip_smask_length_count`, which is the prefix length in bits, so a /24 and a
/30 reachability entry are both 7 bytes (§22, T-17).

Still open:

1. **`isis_system_old_routes_update`** and the three primitives under it. Scanned, not read. Open:
   the exact add/change/delete decisions, and whether a cost-only change is pushed as an update or
   as a delete plus an add (which is observable in the IP table's `Route Table` statistic).
2. **`isis_system_graph_edge_weights_set`** for the `IsisC_TE_Metric` and `IsisC_Delay` graph types.
   Not read. Irrelevant for the port, because those two graphs are only used by the CSPF/TE path we
   are not porting. Also not read: how it maps an entry's `metric` onto an edge weight for the
   plain `IsisC_Metric` graph, although §14.2's arithmetic and the clamping of §14.3 only work if
   the mapping is the identity.
3. **The IP External Reachability TLV's modelled length.** `[tlv.ex]`'s dispatch table sends it to
   the IP-*internal* setter, which reads a `subnet_mask` field that the external info structure does
   not have at that offset (§9.4). The length OPNET computes therefore depends on struct padding and
   on the build's pointer width, and I will not guess it. It must be measured from a reference
   capture before T-27 can compare against OPNET; our port uses the formula the setter was written
   for.
4. **The failure/recovery posting site.** Verified the classification, the interface walk, the route
   deletion and the transition condition; did not read the line that posts
   `ISISC_LS_L*_FAIL_RECOVER_CODE` to the root. Open: whether a node failure posts one code per
   affected level or one per affected interface.
5. **The OMS convergence package's internal timing.** Read its header and both trigger sites; the
   rule that decides when a convergence cycle is closed is inside the package. Our implementation
   must match whatever OSPF already does in our tree, so the number is shared rather than guessed.
6. **The real ISO/RFC TLV code numbers.** Not in the model at all (§9.4); the table's "standard
   code" column is standards knowledge, not something I read. It matters only if we ever want to
   interoperate with a real implementation.
7. **Attribute values stored only as binary whose symbol map I did not decode in full**:
   `TE Metrics.Level-N`'s `IGP Metric` symbol (I read the label and the companion value 10 but not
   which one the loader resolves) and `Nonstop Forwarding.Interface Expires`'s `3 resends` symbol
   (its default *string* is `3 resends`, which I did decode). Neither affects the simulation. The
   defaults that **are** decoded byte for byte and can be relied on: `Administrative Weight` 115
   with the eight symbols 20/90/100/110/115/120/170/220; `Priority.Level-N` 64 with symbols
   0/32/64; `Metrics.Level-N` 10; `Hello Multiplier.Level-N` 3; `Minimum Interval`,
   `Retransmit Interval` and `Min Generation Interval` 5.0 s; `Initial Wait` and
   `Wait Time Increment` 5000.0 ms; `LSP Interval` and `Retransmit Throttle Interval` 33.0 ms;
   `Zero Age Lifetime` 60.0 s; `Refresh Interval.Level-N` 900.0 s; `Max Lifetime.Level-N` 1200;
   `Max Size` 1492; `Multipath Routes Threshold` 6; `System ID Length` 6 (range 1…8);
   `Maximum Area Addresses` 3 (range 1…254); `Maximum Prefixes Allowed` 1000; `Threshold` 75;
   `Nonstop Forwarding.Interface Timer` 10.
8. **Whether any router node model promotes IS-IS statistics under names other than the six of
   §18.1.** I checked one gateway node model in full. The library has 384 node models and the
   router models live outside the extracted tree (`[vm]` shows them under `models/vendor_models`),
   so a vendor model could promote more.
9. **Multiple IS-IS processes.** The attribute tree supports them and the code reads row 0 only
   (§16). Open: what the GUI and `op_runsim` do with rows 1…n — most likely nothing, but I did not
   run a two-process configuration in the VM.
10. **`last_rt_calc_time` being stamped on a deferred calculation** (§4.3). Verified in the code;
    open whether it produces an observable difference from the obvious implementation over a long
    run of frequent changes. We keep OPNET's behaviour either way.
11. **No reference capture exists yet.** Every expected number in §22 that is not a direct
    consequence of a verified constant (the event times, the PDU sizes, the retransmission times)
    is a prediction from this reading, not an observation. The validation harness
    (`sim/docs/validation.md`, and step 1 of `sim/HANDOFF.md`) has to produce the first `opnet.ref`
    before §22 can be called passed against OPNET rather than against itself.

---

## 24. Corrections from the implementation (wave 4)

Everything in this section was found while building `sim/modules/isis` and then **verified in the
reference sources** (same clean-room rule: facts, not expression). Each item says what §1–§23
said, what the model really does, and what our port does.

1. **The DIS's hello rate and advertised holding time (§5.6, T-6).** The `DIS` exit executive
   restores the slow interval on *every* event, including the DIS → DIS self loop a received PDU
   takes, and the enter executive only re-applies the fast one when the FSM has just arrived
   from `Calc DIS`. A DIS on a live LAN therefore sends exactly one IIH at hello ÷ multiplier
   and advertises Holding Time 10 exactly once; everything after that is the slow rate and 30.
   T-6 is rewritten above. Our port reproduces it.
2. **A point-to-point IIH's level (§4.5).** "The PDU's own level" is, for `IsisC_PDU_P2P_IIH`,
   the IIH's own **Circuit Type** field: `isis_pdu_level_get` returns
   `p2p_iih_pdu_ptr->circuit_type` for that type and the level-derived value for every other.
   That is what makes one IIH on a level-1-2 point-to-point circuit raise the adjacency at both
   levels, which T-3 requires. Our port uses the Circuit Type field.
3. **The LAN id before the first election (§5.1, §8.1) — our port agrees with the model, and
   an earlier reading of this item was wrong.** `isis_intf_info_parse` sets **each interface
   FSM's `lan_id_ptr`** to `lan_id(system id, circuit id)`, once per level, before any FSM runs
   (`isis.pr.c:1541` in the level-1 branch and `isis.pr.c:1602` in the level-2 branch);
   `isis_interface_create` does set it to nil and `isis_interface_fsm_sv_init` leaves it alone,
   overwriting only `dis_sysid_ptr` with `ISISC_DEFAULT_SYS_ID` for a broadcast circuit; and
   `isis_interface_dis_elect` recomputes it (`isis_interface_support.ex.c:1159` provisionally and
   `:1213` for a DIS-Other winner). A directory-wide search for assignments finds exactly those
   five, plus the copy into the outgoing IIH at `isis_interface_support.ex.c:361`.

   So a broadcast circuit's IIHs in `Waiting` carry the circuit's **own** LAN id, which is what
   our port sends, and there is **no** nil-LAN-id consequence to reproduce: no latched nil id, no
   nil pseudonode in an LSP and no missing router→pseudonode SPF edge. This item previously
   claimed the opposite and presented our initialisation as a deliberate divergence; it is not a
   divergence at all. `Graph::find_is` refusing an empty id stays as defensive coding, not as a
   reproduction of a reference behaviour. **VERIFIED** `[root.c]`, `[intf.c]`, `[intf.ex]`.
4. **The comparison functions' null answer (§3.1).** `isis_id_compare` and
   `isis_id_and_id_length_compare` return **255** — not 0, not ±1 — when either identifier
   pointer, or either `id` string, is nil. Callers that test `== 0` therefore read "not equal";
   a caller that tests `> 0` (the DIS election) would read "greater". (An earlier version of this
   item justified the sentinel by "keeping a nil id out of a vertex lookup" through the
   nil-LAN-id path of item 3 — that path does not exist, see item 3.) Note that 255 is a
   **sentinel for callers that test for equality**, not an ordering: `Id::operator<` and
   `operator==` have their own total (length, bytes) order, because a function that answers
   "incomparable" cannot be the predicate of a sorted container (§24.23). Also verified there: the `ISISC_DEFAULT_ID_LEN` case uses
   `isis_id_str_len`, i.e. the **hex-string** length, so the prefix comparison really is over
   `min(strlen(a), strlen(b))` characters as §3.1 says. Our `Id::compare` and
   `Id::compare_with_length` return `Id::kIncomparable` (255) for an empty id.
5. **`isis_system_old_routes_update` (§14.5, open item 23.1 — now closed).** After the
   calculation of one level, the model walks the whole route table once, filtered by address
   family, and for each entry:
   * if the entry was **not** recomputed in this run (`last_calc_rte_entry_ptr == nil`) and its
     own level's table did not change — level 1 for `IsisC_Rte_L1_Internal`, level 2 for every
     other type — it is **skipped**. That is what stops a level-2 calculation from deleting the
     level-1 routes, and it is why the caller passes `(l1_changed, OPC_FALSE)` for a level-1 code
     and `(OPC_FALSE, l2_changed)` for a level-2 one. Read item 20 before implementing this:
     the boolean named `l1_changed` / `l2_changed` here is not "the table changed" at all, it is
     `isis_system_route_table_calc`'s unconditional `return true`, i.e. "the SPF ran";
   * otherwise, if `last_update_time < now`, the route is deleted from the IS-IS table **and**
     from the IP common route table;
   * otherwise the entry was recomputed: if it had a previous-run entry it is pushed as an IP
     **update** — in both branches of the comparison, so a cost-only change and an unchanged
     entry are both pushed — and if it had none it is added.
   `isis_system_route_update` itself has two paths: when the new entry **and** the previous-run
   entry each hold exactly one next hop it calls `Inet_Cmn_Rte_Table_Entry_Update`, which
   rewrites that one row in place (old next hop, new next hop, new port info, new cost);
   otherwise it deletes the destination's rows for this routing process (leaving the IS-IS entry
   alone) and adds every next hop again. `isis_system_route_add` adds **one IP row per next
   hop**, each with the next hop's interface index and name, the entry's cost, the routing
   process id and the weight `isis_system_admin_weight_get` returns for the prefix;
   `isis_system_route_delete` removes the destination's rows for this process, and destroys the
   IS-IS entry only when its caller asks.
   Our port implements the walk exactly as described in `old_routes_update`, and pushes every
   update as a withdraw followed by an install of each next hop, because our FIB has no
   single-row rewrite; the resulting table content is the same.
6. **`retrans_interval` is per (interface, level)** (§5.8): the PSNP tick compares
   `intf_fsm_ptr->retrans_count` against `intf_fsm_ptr->retrans_interval`, both on the interface
   FSM, not on the shared interface. Everything else about the tick is as §5.8 describes,
   including the absence of an efficiency guard and the `op_sim_time() + 1` re-arming.
7. **A parked interrupt loses its ICI (§4.1).** The replay of §4.1 runs inside
   `isis_start_processing`, where the current interrupt is the start interrupt, so
   `op_intrpt_ici()` no longer returns the indication ICI that carried the receiving interface.
   OPNET's `isis_message_receive` reads the interface out of that ICI, so a PDU parked in `Wait`
   is dropped on replay in the reference model. Our port latches the receiving interface index
   with the rest of the event and parks it too, so the very first ISH of a run — the one that
   arrives before the peer has started — is delivered, and a point-to-point adjacency comes up
   at the start time instead of one hello interval later. The difference is observable in T-2.
8. **The modelled packet size is not settled (§9.1).** The packet format (`isis_pdu.pk.m`)
   declares three fields: `Type`, whose own description says it adds nothing to the PDU size;
   `Header`, a fixed **64 bits**; and `PDU Fields`, a structure field whose size is whatever the
   call that sets its value declares. Two calls decide the size: `op_pk_nfd_set` on `PDU Fields`,
   whose size argument is `pdu_len` — a byte count (`isis_interface_support.ex.c:522`) — and
   `op_pk_bulk_size_set` with `pdu_len * 8 - ISISC_PDU_HEADER_LEN` (`:532`, `:535`). OPNET's
   total size is the sum of the field sizes plus the bulk size, so with `S` for whatever the
   `PDU Fields` structure contributes:

   ```
   total = 0 + 64 + S + (8*pdu_len - 64) = 8*pdu_len + S
   ```

   Each reading of `S` rests on one assumption, and all three are coherent:

   | assumption about the `size` argument of `op_pk_nfd_set` | `S` | total |
   |---|---|---|
   | a structure field's set size does not count towards the total | `0` | `8*pdu_len` (ours) |
   | it is accounted in **bits**, as the kernel documents it | `pdu_len` | `9*pdu_len` |
   | it is accounted in **bytes**, as the model passes it | `8*pdu_len` | `16*pdu_len` |

   The second is the reading of the kernel's own documentation, but the library does not behave
   as if it held: `rip_v3.pr.c:1607` and `ethernet_mac_v2.pr.c:1385` pass `sizeof (struct)` — a
   byte count — to the same parameter, and an Ethernet frame whose `fields` structure
   contributed `sizeof (EthT_Frame_Fields)` **bits** would carry a header several bytes short of
   the real one. So the argument looks like bookkeeping for the copy/destroy procedures rather
   than the wire size, which is why we keep `8*pdu_len` — exactly the number the bulk-size
   arithmetic was written to produce. The relative sizes are the same in all three readings, so
   only an absolute comparison against a reference capture can settle it (open item 2). T-17
   asserts the modelled `pdu_len` field by field, which is the part that is certain, plus our
   `pdu_len * 8`; `pdu_to_packet` is one line if a capture decides otherwise.
9. **The first CSNP of a LAN carries nothing (T-15).** The CSNP timer starts when the first
   adjacency reaches `Up`, which on the LAN of T-4 is 20.000, but the first LSP is not generated
   until the DIS election at 25.000, so the tick at 20.000 finds an empty database and sends no
   PDU. T-15's count is three per router, not four.
10. **The point-to-point IIH chain carries a freed pointer in the model.**
   `isis_neighbor_fsm_p2p_iih_timer_set` is scheduled with the neighbour as its argument, but the
   event handle lives on the shared interface and is cancelled only when the interface goes down
   (§5.2), so a neighbour that dies of a hold-timer expiry leaves the chain armed with a pointer
   into freed memory. Our port schedules the chain with the interface FSM instead, which produces
   the same IIH (the PDU is built from the level FSM) and keeps the chain running until the
   interface goes down.
11. **The next hop of a directly attached prefix is the local interface's own address.** When
   the shortest path's first edge ends at an ES vertex, `isis_system_nh_entries_add` installs
   `intf_ptr->ip_address` -- the local interface's address, not an unspecified one -- with the
   interface index the reachability entry carries. The same function takes the next-hop address
   from the *second* edge's neighbour entry when a pseudonode edge was resolved, and from the
   first edge's otherwise, which is what §14.2 describes. Its duplicate check compares the
   candidate against the *local interface's* address rather than against the address being
   installed, so it almost never fires; ours compares the (address, interface) pair it is about
   to install, which is the check that was meant.
12. **`isis_ls_lsp_generate` tests the interface STATE, not the election result**, when it picks
   the pseudonode id for a broadcast circuit: `intf_state == IsisC_Intf_State_DIS_Other` selects
   the DIS neighbour's LAN id and everything else selects the circuit's own `lan_id_ptr`. A
   circuit that is still in `Waiting` therefore advertises its own LAN id.
13. **`isis_ls_sim_efficiency_check` takes an `int`**, so the interval in `now + interval <
   Isis_Stop_Time` is truncated. It matters for the DIS's hello interval of 10/3, which is
   compared as 3.
14. **The simulation-efficiency check gates the send, not only the re-arming.** All three
   periodic chains are written as `if (isis_ls_sim_efficiency_check (interval)) { if (handle is
   free) { send the PDU; schedule the next call; } }`, so a chain whose next firing would fall at
   or after `Isis_Stop_Time` sends nothing at the current firing either. The last PDU of a chain
   is therefore one interval before the stop time; T-33 is rewritten above.
15. **`isisnl_missing_interface_attr_row` has no call site** (§20.1, §20.2, §16.2). The whole
   standard library holds exactly three references to it: the declaration in the header, the
   definition, and its own `FIN` marker. An interface that runs IS-IS but has no matching
   `Interface Information` row is skipped **silently** -- `isis_intf_info_parse` simply
   `continue`s on an invalid row objid -- so there are **seven** live log call sites, not eight:
   three configuration errors, three configuration warnings (too many NETs, a misconfigured
   interface, a metric too large) and one packet discard. Our port calls the writer where the
   model is silent, because an interface IS-IS was asked to run on and did not is exactly what a
   user has to be told.
16. **A loopback's coarse state is `Loopback`, not `Up`**, and `ISIS_INTF_IS_UP` tests for `Up`
   exactly, so nothing can be transmitted on a loopback; LSP generation skips only `Down`, which
   is why the loopback's address still reaches the LSP (§13.3). The attribute-row lookup is also
   skipped for a loopback, so a loopback needs no `Interface Information` row at all.
17. **`isis_gw.ex.c` has no simulation-time call site (new, §21.7).** The file is a set of
    `oms_gw` graph-walk handlers -- neighbour query, through-neighbour query, usefulness query,
    collection and dealloc handlers over `Objid`s and links -- used to walk the *network model*
    rather than the running simulation. Nothing in the three process models, the support files or
    anything else under `std/` calls them; only `include/isis_gw.h` declares them. They are
    scenario-build-time helpers (the kind the deployment wizards use), so the module needs
    nothing for them, and this spec's scope is unaffected.
18. **`Stop` has no outgoing transition** (§4). An event there is a missing-transition abort in
   OPNET. Our port gives `Stop` a default self loop that destroys an arriving PDU, so one
   misconfigured node cannot end a whole simulation run; the node stays as dead as the model's.
19. **A redundant INTERFACE_UP disables a circuit for the rest of the run** (§4.4, §5). Only
   `Down` and `Waiting` have a default transition, so an INTERFACE_UP delivered to a circuit in
   `Point-to-Point`, `DIS`, `DIS-Other` or `Calc DIS` is a missing-transition condition --
   `FSM_TEST_LOGIC` in OPNET, i.e. an aborted simulation run; in our engine it sets the
   process's failed flag, which disables it for good: no further hellos, no neighbour and no LSP
   from that circuit. There is no reference behaviour to reproduce here: in every sequence the
   model's own failure and recovery handling produces, the circuits are already in `Down` when
   `isis_link_fail_recover` or `isis_system_status_change` invokes them with
   `ISISC_INTERFACE_UP_CODE`, and for any other sequence the model's answer is to end the run.
   Our IP event relay reaches three ordinary sequences the model would abort on: a cable
   replaced while the node is still failed and the node then recovered, a node recovery with no
   preceding failure, and a link recovery for a link that never failed. We therefore drop an
   INTERFACE_UP aimed at a circuit that is not in `Down`; the level still counts as affected,
   because the model ORs the whole circuit type into `failed_circuit_type` once, outside the
   per-level invokes. The down direction needs no guard, since `Down` absorbs INTERFACE_DOWN
   through tr_49. T-38, T-38b and T-38c pin all three sequences. **VERIFIED** `[intf.c]`,
   `[root.c]`.
20. **`isis_system_route_table_calc` returns "the SPF ran", not "the table changed"** (§13.7,
   §14.2, §14.5). Its last statement is an unconditional `return OPC_TRUE` and it never looks at
   what `isis_system_route_install` answered, so the single boolean the caller keeps — and hands
   to **both** `isis_system_old_routes_update` and the level-2 LSP regeneration of §13.7 step 4 —
   means only that the SPF ran. The comments in §13.7 call it "the table changed", which is how
   our first port read it, and that reading is a permanent FIB blackhole: `route_install`
   answers false for every prefix a better-typed entry already holds, so on a level-1-2 router
   the level-2 run's "changed" flag is false on every single run and no level-2 route could ever
   be deleted. Step 3 also runs for **every** code, inside or outside a change. T-36 and T-37
   pin it. **VERIFIED** `[sys.ex]`, `[root.c]`.
21. **Inputs the model never validates have to be bounded by the port** (§9.3, §5.8). OPNET hands
   PDUs around as structures and decodes nothing, so it never validates a PDU field, and it
   reads its timer attributes without a range check either; our serialised PDU and our attribute
   reads can carry anything. Four such inputs reach arithmetic that is undefined over their full
   range — some off the wire, some out of the attribute tree — and all four are now bounded
   where they enter the model:
   * an IIH's **Holding Time** is 16 bits wide in ISO 10589. The model keeps it as an `int`
     (`isis_pdu_support.h`, and `isis_neighbor_hold_timer_reset` takes an `int` too) in a
     structure it never serialises, so in the reference it has no wire width at all and no
     bound either; the 32-bit wire field and this clamp are both ours. Unclamped it overflowed
     int64 inside `SimTime::from_seconds`, left the neighbour with no hold timer at all, and
     gave a platform-dependent answer, because `llround` out of range is unspecified. Clamped
     to `kMaxHoldingTime` on decode and, before the double-to-integer cast, on send -- so a
     configuration whose `Hello Interval` x `Hello Multiplier` exceeds 65535 advertises 65535
     where the model would advertise the product. No conforming IIH can carry more.
   * `isis_ls_sim_efficiency_check`'s truncation to `int` (§24.13) is undefined for an
     out-of-range double; we clamp before truncating, which cannot change the answer.
   * `Timers.Retransmit Interval` is counted in whole seconds by a tick counter the model really
     does keep in a `short` (`isis_defs.h:319`, beside the `double retrans_interval` it is
     compared against, §5.8), so an interval above 32767 never reaches the reset and the counter
     overflows on the way there. Our counter is unsigned 32-bit and the attribute is
     clamped to `kMaxRetransmitInterval`, which keeps the documented "every
     ceil(Retransmit Interval) seconds" behaviour for every reachable configuration.
   * the **LSP id** of a received LSP, and of every SNP entry, must be `system_id_len + 2` bytes
     (§3.3). An id of any other length used to create a database entry `AreaLspDb::find` could
     never find again — the lookup is the model's prefix comparison, which answers
     `kIncomparable` for an empty id — so it could not be replaced by the real LSP nor removed,
     and `ls_lsp_entries_list_create` re-advertised it in every CSNP. Such an id now takes the
     existing packet-discard path. T-39, T-39b, T-40 and T-42 pin all of it.
22. **The two kill-neighbour paths of the model are not symmetric** (§5.7, §7.1). The
   point-to-point address-family mismatch invokes the neighbour with `ISISC_KILL_NBR_CODE`
   directly (`isis_interface_fsm.pr.c`, the `IsisC_PDU_P2P_IIH` branch), and the neighbour's
   `Down` state cancels the hold timer, posts the state change and destroys **its own process**
   and nothing else — `FSM_TRANSIT_MISSING ("Down")`. Nothing removes the `IsisT_Neighbor` from
   the interface's neighbour list, unlike the hold-timer path, which goes through
   `isis_interface_seek_and_destroy_neighbor`. The circuit is then stuck until the interface
   itself goes down: the peer's ISH finds one neighbour with a matching system id and has
   "nothing to do", and every later IIH is handed to a neighbour whose process is gone. We
   reproduce the asymmetry, because it is the reference's; the only difference is that our
   `op_pro_invoke` fails silently where OPNET invokes a destroyed process. The path is
   unreachable between our own routers (`intf_info_parse` sets every interface to IPv4, so the
   intersection is never empty) and needs an injected peer. T-43 pins it so that it cannot be
   "tidied up" by accident. **VERIFIED** `[intf.c]`, `[nbr.c]`, `[intf.ex]`.
23. **A comparison function that answers "incomparable" cannot order a container** (§3.1,
   item 4). `isis_id_compare` and `isis_id_and_id_length_compare` answer 255 for a nil
   identifier, and that is the right thing for the callers that test `== 0`. It is not an
   ordering: 255 is neither `< 0` nor `== 0`, so an empty id was incomparable to every other id
   without being equivalent to it, and a `std::set<Id>` silently merged two distinct keys. Our
   `Id::operator<` and `operator==` therefore have their own (length, bytes) total order, which
   agrees with `compare_with_length` for every pair of non-empty ids; the comparison *functions*
   keep the model's sentinel, uniformly, for both ids nil as well.
