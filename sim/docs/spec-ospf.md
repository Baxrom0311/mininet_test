# spec-ospf — OPNET Modeler 14.5 OSPFv2 (`ospf_v2` / `ospf_process` / `ospf_interface_v2` / `ospf_neighbor_v2`)

Behaviour specification for a from-scratch NetLab `ospf` module, written from a study of the real
OPNET 14.5 standard model library on this machine (`~/opnet_std/std/ospf/`, `~/opnet_std/std/include/`).
Everything below is a paraphrase in our own words; no OPNET text, code, comment or model file is
reproduced. Identifier names (states, events, attributes, statistics, packet fields, constants) are
kept verbatim, because our implementation must expose the same names — that is a fact about the
interface we have to reproduce, not copied prose.

The reader is an engineer who will implement OSPFv2 in C++23 on the NetLab process/FSM engine
(`sim/docs/process.md`) without ever looking at OPNET.

## Source tags

Every claim below carries a tag naming the file it came from, and is marked **VERIFIED** (I read it
in that file and say what I saw) or **UNVERIFIED** (inference, RFC knowledge, or something the files
do not show). Unmarked table rows inherit the VERIFIED/UNVERIFIED marking stated for the table.

| tag | file (under `~/opnet_std/std/`) | how read |
|---|---|---|
| `[const.h]` | `include/ospf_const_v2.h` (175 lines) | read in full |
| `[defs.h]` | `include/ospf_defs.h` (430 lines) | read in full |
| `[lsa.h]` | `include/ospf_lsa.h` (354 lines) | read in full |
| `[intf.h]` `[nbr.h]` `[area.h]` `[djk.h]` `[msg.h]` `[pkt.h]` `[proc.h]` `[rte.h]` `[sup.h]` `[vl.h]` `[err.h]` `[log.h]` | `include/ospf_interface.h`, `ospf_neighbor.h`, `ospf_area.h`, `ospf_djk.h`, `ospf_msg.h`, `ospf_pkt_sup.h`, `ospf_process.h`, `ospf_rte_table.h`, `ospf_sup.h`, `ospf_virtual_links.h`, `ospf_error.h`, `ospf_notif_log_support.h` | read in full |
| `[v2.c]` | `ospf/ospf_v2.pr.c` (3284 lines) — root process, generated C | FSM block read in full; function block read selectively |
| `[proc.c]` | `ospf/ospf_process.pr.c` (5495 lines) — per-process child | FSM block + message handlers read |
| `[intf.c]` | `ospf/ospf_interface_v2.pr.c` (3204 lines) | FSM block + DR election + timers read in full |
| `[nbr.c]` | `ospf/ospf_neighbor_v2.pr.c` (1714 lines) | read in full |
| `[vintf.c]` | `ospf/ospf_virtual_interface_v2.pr.c` (506 lines) | read in full |
| `[intf.ex]` `[nbr.ex]` `[area.ex]` `[lsa.ex]` `[msg.ex]` `[djk.ex]` `[rte.ex]` `[sup.ex]` `[vl.ex]` `[pkt.ex]` `[log.ex]` `[err.ex]` `[map.ex]` `[cspf.ex]` | `ospf/ospf_interface_v2.ex.c`, `ospf_neighbor_v2.ex.c`, `ospf_area_v2.ex.c`, `ospf_lsa_v2.ex.c`, `ospf_msg_v2.ex.c`, `ospf_djk_v2.ex.c`, `ospf_rte_table_v2.ex.c`, `ospf_sup.ex.c`, `ospf_virtual_links.ex.c`, `ospf_pkt_sup.ex.c`, `ospf_notif_log_support.ex.c`, `ospf_error.ex.c`, `ospf_rte_map_support.ex.c`, `cspf_support.ex.c` | read as cited |
| `[pk]` | `ospf/ospf_hello_v2.pk.m`, `ospf_dbase_desc_v2.pk.m`, `ospf_ls_request_v2.pk.m`, `ospf_ls_update_v2.pk.m`, `ospf_ls_ack_v2.pk.m` | binary; decoded with a length-prefixed tokenizer + `xxd` |
| `[attr]` | `ospf/ospf_v2.pr.m` (309 164 bytes, binary) | attribute interface decoded with `strings -t d` + `xxd`; IEEE-754 big-endian doubles decoded by hand |
| `inferred` | not in the files | marked UNVERIFIED everywhere it appears |

Two things are worth stating up front, because they shape the whole port:

1. **There is no `ospf_nbr_v2` and there are no `ospf_*.ic.m` ICI formats.** The neighbour FSM is
   `ospf_neighbor_v2`, and OSPF carries no ICI of its own: `find ~/opnet_std/std -name 'ospf*.ic.m'`
   returns nothing (138 `.ic.m` files exist in the library, none of them OSPF's). All intra-OSPF
   parameter passing is done through C structures handed over on process invocation, and the only
   ICIs OSPF touches are IP's (`ip_encap_ind`-style) and the redistribution ICI owned by IP.
   **VERIFIED** `[defs.h]`, directory listing of `~/opnet_std/std/ospf/`.
2. **OSPFv2 and OSPFv3 share one code base** in OPNET 14.5. Every process model and support file is
   version-switched on `OspfT_Version` (`OspfC_Version_2` = 2, `OspfC_Version_3` = 3). This document
   specifies the v2 paths only, and says explicitly where a v2/v3 switch exists.
   **VERIFIED** `[defs.h]` (`OspfT_Version`), `[intf.c]`, `[nbr.c]`.

Table of contents

1. Model hierarchy: what runs where
2. Constants, enumerations and architectural values
3. `ospf_v2` — root process state table
4. `ospf_process` — per-process (per-AS) state table and message dispatch
5. `ospf_interface_v2` — interface FSM, DR/BDR election, Hello protocol
6. `ospf_neighbor_v2` — neighbour FSM and database exchange
7. Packet formats
8. LSAs: types, fields, bit sizes, ageing, flooding, installation
9. Link-state database and SPF
10. Areas, summarisation, external routes, virtual links
11. Authentication, graceful restart, demand circuits
12. Attributes: exact names and defaults
13. Timers (summary card)
14. Statistics
15. Log messages and traces
16. Deliberate simplifications versus RFC 2328
17. How this plugs into the existing NetLab modules; missing `op_*` KPs
18. Acceptance tests
19. What I could not verify, and why

---

## 1. Model hierarchy: what runs where

OPNET models OSPF as a **four-level process tree** inside one processor module named `ospf` in the
router node model. **VERIFIED** `[v2.c] [proc.c] [intf.c] [nbr.c]`.

| level | process model | multiplicity | what it owns |
|---|---|---|---|
| 0 | `ospf_v2` | exactly one per node (root process of the `ospf` module) | module data, the process-registry record, the global statistics, the IP discovery, reading the whole `OSPF Parameters` attribute tree, the array of per-AS `OspfT_Process_Data`, and forwarding every received packet to the right child |
| 1 | `ospf_process` | one dynamic child per row of `OSPF Parameters.Processes` (one per OSPF process tag / AS) | one `OspfT_Router`: router ID, area list, AS-external LSA lists, the OSPF routing table, the SPF scheduler, redistribution, and all five message handlers |
| 2 | `ospf_interface_v2` (or `ospf_virtual_interface_v2` for a virtual link) | one dynamic child per OSPF-enabled IP interface per process | one `OspfT_Interface`: interface state machine, Hello timer, wait timer, DR/BDR election, delayed-ack list, network-LSA origination |
| 3 | `ospf_neighbor_v2` | one dynamic child per neighbour per interface | one `OspfT_Neighbor`: neighbour state machine, DD sequence number, master/slave flag, the three per-neighbour LSA lists, inactivity timer, retransmission timers |

**VERIFIED** `[defs.h]` for the data structures (`OspfT_Router` holds `area_list_ptr` and
`backbone_area_ptr`; `OspfT_Area` holds `interface_list_ptr`; `OspfT_Interface` holds
`neighbor_list_ptr`; each of `OspfT_Interface`/`OspfT_Neighbor` holds a `Prohandle proc_handle`).
**VERIFIED** `[v2.c]` for the per-AS array (`process_data_array`, sized by `as_count` =
child count of the `Processes` compound attribute).

Note the *area* is **not** a process. An `OspfT_Area` is a plain C structure hanging off the router,
and all area logic lives in `ospf_area_v2.ex.c` called from whichever process is running.
**VERIFIED** `[defs.h] [area.ex]`.

### 1.1 Invocation model

Levels 1–3 are invoked in two different ways, and the model has to be able to tell them apart:

- **Direct kernel invocation** (`op_pro_invoker` returns mode `OPC_PROINV_DIRECT`): the event is read
  from the interrupt code, i.e. `op_intrpt_code()` *is* the `OspfT_Interface_Event` /
  `OspfT_Neighbor_Event` enum value.
- **Parent invocation** (`op_pro_invoke`): the event travels in argument memory, as
  `OspfT_Interface_Invoke_Info.interface_event` / `OspfT_Neighbor_Invoke_Info.neighbor_event`.

**VERIFIED** `[intf.c]` `ospf_interface_current_event`, `[nbr.c]` `ospf_neighbor_current_event` —
both functions are literally that two-way branch.

The invoke-info structures are the only "ICI" OSPF has:

`OspfT_Interface_Invoke_Info` **VERIFIED** `[defs.h]`:

| field | type | meaning |
|---|---|---|
| `interface_objid` | `Objid` | row of the `Interface Information` attribute table (or `OPC_OBJID_INVALID` when the row is missing) |
| `interface_ptr` | `OspfT_Interface*` | the interface this invocation is about |
| `ip_interface_ptr` | `IpT_Interface_Info*` | the IP interface it sits on |
| `reference_bandwidth` | `double` | bits/s, used for the auto cost |
| `interface_event` | `OspfT_Interface_Event` | the event |

`OspfT_Neighbor_Invoke_Info` **VERIFIED** `[defs.h]`: `neighbor_ptr`, `neighbor_event`,
`neighbor_addr` (`InetT_Address`), `neighbor_priority` (`int`).

### 1.2 What the root process registers

At `OPC_INTRPT_BEGSIM`, in the `Init` enter executive, `ospf_v2`: **VERIFIED** `[v2.c]`

- stores its own `Objid`, its own `Prohandle`, and the parent node `Objid`;
- initialises `global_ospf_area_table[0..OspfI_Max_Area_Stat-1]` to `-1` (the discontiguous-area-ID →
  contiguous-area-index map);
- registers itself in the model-wide process registry with the attribute `protocol = "ospf"`;
- registers the higher-layer protocol label `"ospf"` with the protocol number `IpC_Protocol_Ospf`;
- registers the global statistics (§14) once per simulation, guarded by a global
  `OspfI_Global_Init` flag;
- initialises the notification-log handles and all the support packages;
- reads the simulation attribute `IP Routing Table Export/Import` once (cached in
  `routing_table_import_export_flag`);
- registers the convergence statistics under `OmsC_Protocol_OSPF` with the local names
  `OSPF.Router Convergence Duration`, `OSPF.Router Convergence Activity` and the parent (global)
  names `OSPF.Network Convergence Duration (sec)`, `OSPF.Network Convergence Activity`.

In the `Init` **exit** executive (i.e. on the *second* interrupt, the one that leaves `Init`),
and only if OSPF is actually enabled on the node: **VERIFIED** `[v2.c]`

- installs the module memory (`OspfT_Module_Data`) so that children can reach it;
- discovers IP (`ospf_ip_discover`);
- sets `OspfI_Area_Id_Backbone` to the default (all-zero) address, i.e. **area 0.0.0.0**;
- creates the two multicast addresses `OspfI_All_Spf_Routers = 224.0.0.5` and
  `OspfI_All_Dr_Routers = 224.0.0.6`;
- reads `OSPF Parameters`, and **aborts the simulation with a fatal error if that compound attribute
  has anything other than exactly one row**;
- for each row of `Processes`: reads `Process Tag` (a string, mapped to an integer index by
  `ip_ospf_process_tag_index_get`), `Instance ID`, `VRF Name` and `Version`, creates the
  `OspfT_Router`, creates the OSPF routing table bound to that VRF, and publishes in the registry
  one `IpT_Rte_Info` per process under the key `"routing information <tag>"` plus a pointer to the
  router ID under `"router id <index>"`;
- publishes `process count` in the registry;
- publishes `"routing information"` (unqualified) pointing at **process index 0** — this is the only
  process MPLS can see;
- publishes `"CSPF Graph"` (pointer to process 0's CSPF graph) and `"CSPF Route Function"`
  (`cspf_rte_compute`).

The install hook for routes is `ospf_route_install`, stored as `inet_install_proc` in the
`IpT_Rte_Info`. **VERIFIED** `[v2.c]`.

### 1.3 Stream wiring

The `ospf` module has exactly one input stream from IP, index 0 (`#define OSPF_INSTRM 0`), and an
output stream index to IP discovered at init and kept in the state variable
`ospf_router_ip_outstrm` / `OspfT_Router.ip_outstrm`. **VERIFIED** `[v2.c] [defs.h]`.

---

## 2. Constants, enumerations and architectural values

All of §2 is **VERIFIED** from `[const.h]`, `[defs.h]` and `[lsa.h]` unless a row says otherwise.

### 2.1 Architectural constants `[const.h]`

| name | value | unit |
|---|---|---|
| `OSPFC_LS_REFRESH_TIME` | 1800 | s (30 min) |
| `OSPFC_MIN_LS_ARRIVAL` | 1 | s |
| `OSPFC_MIN_LS_INTERVAL` | 5 | s |
| `OSPFC_MAX_AGE` | 3600 | s (1 h) |
| `OSPFC_MAX_AGE_DIFF` | 900 | s (15 min) |
| `OSPFC_LS_INFINITY` | −1 | metric sentinel (**note the sign**: OPNET uses −1, not RFC 2328's 0xFFFFFF) |
| `OSPFC_MAX_LINK_METRIC` | 65535 | metric clamp for auto-computed interface cost |
| `OSPFC_BACKBONE_AREA_ID` | 0 | area id 0.0.0.0 |
| `OSPFC_INTER_AREA_ID` | −1 | pseudo-area id used only as a routing-table key for inter-area routes |
| `OSPFC_AREA_ID_INVALID` | `IPC_ADDR_INVALID` | |
| `OSPFC_ROUTER_ID_INVALID` | `IPC_ADDR_INVALID` | |
| `OSPFC_COST_AUTO_CALCULATE` | −1 | sentinel in the `Cost` attribute |
| `OSPFC_INTERFACE_BANDWIDTH_DEFAULT` | −1.0 | |
| `OSPFC_INTERFACE_DELAY_DEFAULT` | −1.0 | |
| `OSPFC_STR_LEN` | 512 | |
| `OSPFC_CONNECTION_CLASS` | 1 | IP connection class used for OSPF datagrams |
| `OSPFC_SPF_CALC_CODE` | 60 | interrupt code that means "do the SPF calculation" |
| `OSPFC_START` | 150 | interrupt code that starts a process (defined in `[v2.c]`/`[proc.c]`, not in the header) |
| `OSPFC_MAX_LSDB_LEN` | 1024·1024 | bytes, buffer cap for the LSDB text export |
| `OspfI_Max_Area_Stat` | 16 | max number of areas for which per-area statistics are kept |
| `OSPFC_HELLO_NUM_STATIC_FIELDS` | 3 | number of fields in the Hello packet format |
| `OSPFC_INTF_NUM_STATES` / `OSPFC_INTF_NUM_EVENTS` | 7 / 7 | |
| `OSPFC_NBR_NUM_STATES` / `OSPFC_NBR_NUM_EVENTS` | 8 / 13 | |
| `OSPFC_MPLS_DISABLED` / `OSPFC_MPLS_ENABLED` | 0 / 1 | |
| `OSPFC_DEFAULT_ROUTE_DO_NOT_ORIGINATE` / `_ORIGINATE` / `_ORIGINATE_ALWAYS` | 0 / 1 / 2 | `[v2.c]` |
| `OSPFC_SPF_CALC_PERIODIC` / `OSPFC_SPF_CALC_LSA_DRIVEN` | 0 / 1 | `[v2.c] [proc.c]` |
| `OSPFC_INTF_LSA_ORIGINATE_CODE` / `OSPFC_NBR_LSA_ORIGINATE_CODE` | 1 / 2 | `[defs.h]`, interrupt codes for the deferred ("lazy") LSA origination call |

Multicast addresses: `224.0.0.5` (AllSPFRouters) and `224.0.0.6` (AllDRRouters), created at init.
**VERIFIED** `[v2.c]`.

### 2.2 Message types `[const.h]`

| name | value |
|---|---|
| `OSPFC_MSG_TYPE_HELLO` | 1 |
| `OSPFC_MSG_TYPE_DBASE_DESC` | 2 |
| `OSPFC_MSG_TYPE_LSR` | 3 |
| `OSPFC_MSG_TYPE_LSU` | 4 |
| `OSPFC_MSG_TYPE_LSACK` | 5 |

`OSPFC_PKT_FIELD_TYPE = 0` is the index of the `type` field in every OSPF packet format.

### 2.3 Flag bitmasks `[const.h]`

Database-Description flags (the "IMS" bits): `MASTER = 1<<0`, `MORE = 1<<1`, `INIT = 1<<2`.
Note this is **not** the RFC 2328 bit assignment (RFC: I = 0x04, M = 0x02, MS = 0x01 — the values
coincide, but OPNET names them `MASTER/MORE/INIT` with MASTER as the low bit, which happens to match
RFC's MS). **VERIFIED** `[const.h]`.

Router-LSA option flags, two parallel sets with **different bit assignments**, which is a trap:

| set | `[const.h]` (`OSPFC_MSG_ROUTER_LINKS_*`) | `[lsa.h]` (`OSPFC_LSA_ROUTER_*`) |
|---|---|---|
| ABR / area border (B bit) | `AREA_BORDER_SET = 1<<0` | `ABR = 1<<0` |
| ASBR (E bit) | `ASBR_SET = 1<<1` | `ASBR = 1<<1` |
| virtual-link endpoint (V bit) | `VIRTUAL_SET = 1<<2` | `VIRTUAL_ENDPOINT = 1<<2` |

They agree. **VERIFIED** `[const.h] [lsa.h]`. The accessor macros `ospf_lsa_router_abr`,
`ospf_lsa_router_asbr`, `ospf_lsa_router_virtual_endpoint` each first check that the LSA is of type
`OspfC_Lsa_Router_Links` and return 0 otherwise. **VERIFIED** `[lsa.h]`.

Generic message option flags: `OSPFC_MSG_TOS_SET = 1<<0`, `OSPFC_MSG_EXT_SET = 1<<1` (the T and E
bits of the OSPF Options byte). **VERIFIED** `[const.h]`.

### 2.4 Component sizes in bits `[const.h]`

| name | bits | bytes |
|---|---|---|
| `OSPFC_MSG_LSAH_SIZE` (one LSA header) | 160 | 20 |
| `OSPFC_MSG_ROUTER_LINKS_SIZE` (one router-LSA link entry) | 96 | 12 |
| `OSPFC_MSG_NETWORK_LINKS_SIZE` (one attached-router entry) | 32 | 4 |

One LS-request entry is also counted as 96 bits (type + Link State ID + Advertising Router);
this constant is not in the header but is hard-coded in the `Loading` enter executive.
**VERIFIED** `[nbr.c]` (`max_lsr_headers = (mtu_bits − lsr_header_size) / 96`, and
`op_pk_nfd_size_set(..., "LSA_header_list", max_lsr_headers * 96)`).

### 2.5 Enumerations

`OspfT_Interface_Type` **VERIFIED** `[defs.h]`:
`Pt_To_Pt` = 0, `Broadcast` = 1, `Non_Broadcast` = 2, `Pt_To_Multi_Pt` = 3, `MANET` = 4,
`Virtual_Link` = 5.

`OspfT_Interface_State` **VERIFIED** `[defs.h]` (7 values, ordered):
`Down` = 0, `Loopback` = 1, `Waiting` = 2, `Pt_To_Pt` = 3, `DR_Other` = 4, `Backup` = 5, `DR` = 6.

`OspfT_Interface_Event` **VERIFIED** `[defs.h]` (7 values):
`Intf_Up` = 0, `Wait` = 1, `Bkup_Seen` = 2, `Nbr_Change` = 3, `Loop_Ind` = 4, `Unloop_Ind` = 5,
`Intf_Down` = 6.

`OspfT_Neighbor_State` **VERIFIED** `[defs.h]` (8 values, ordered — the order matters, the model
compares states with `<` and `>=`):
`Down` = 0, `Attempt` = 1, `Init` = 2, `Two_Way` = 3, `Ex_Start` = 4, `Exchange` = 5, `Loading` = 6,
`Full` = 7.

`OspfT_Neighbor_Event` **VERIFIED** `[defs.h]` (13 values):
`Hello_Rcvd` = 0, `Start` = 1, `Two_Way_Rcvd` = 2, `Neg_Done` = 3, `Exchg_Done` = 4,
`Bad_Ls_Req` = 5, `Load_Done` = 6, `Adj_OK` = 7, `Seq_Num_Mismatch` = 8, `One_Way_Rcvd` = 9,
`Kill_Nbr` = 10, `Inactive_Timer` = 11, `Ll_Down` = 12.

`OspfT_Area_Type` **VERIFIED** `[defs.h]`:
`Normal` = 0, `Stub` = 1, `Totally_Stub` = 2, `OspfC_Area_Types_Num` = 3. The header states in so
many words that NSSA and NSSA-Totally-Stub enum values are deliberately absent because those area
types are not supported, and that the enum values match the attribute's symbol values — so a
configuration that selects NSSA in the GUI has no enum to land on. See §10.3 and §16.

`OspfT_Lsa_Type` **VERIFIED** `[lsa.h]`:
`Router_Links` = 1, `Network_Links` = 2, `Network_Summary_Links` = 3, `ASBR_Summary_Links` = 4,
`AS_External_Links` = 5, `Inter_Area_Prefix_Links` = 6, `Inter_Area_Router` = 7,
`Intra_Area_Prefix_Links` = 8, `Link_Links` = 9, `AS_External_V3` = 10.
Values 6–10 are OSPFv3 only; **there is no type 7 (NSSA-external) LSA in the v2 sense** — the
enumerant 7 is reused for the v3 Inter-Area-Router LSA. See §10.3.

`OspfT_Lsa_Router_Link_Type` **VERIFIED** `[lsa.h]`:
`Point_To_Point` = 1, `Transit_Net` = 2, `Stub_Net` = 3, `Virtual_Link` = 4.

`OspfT_Lsa_AS_External_Link_Type` **VERIFIED** `[lsa.h]`:
`Type_1` = 1, `Type_2` = 2 (E1 and E2 metric types).

`OspfT_Dr_Status` **VERIFIED** `[intf.c]` (local to the interface process):
`Dr` = 0, `Backup` = 1, `Other` = 2.

### 2.6 Field-index constants

OPNET addresses the sub-fields of the structured packet payloads by integer index. These indices are
the on-the-wire field order, so they double as the field table for §7/§8.
**VERIFIED** `[const.h]`:

LSA header (`OSPFC_MSG_LSAH_FD_*`): 1 = `AGE`, 2 = `OPTIONS`, 3 = `TYPE`, 4 = `LINK_STATE_ID`,
5 = `ADV_ROUTER_ID`, 6 = `SEQ_NUM`, 7 = `INFO`.

LS request entry (`OSPFC_MSG_LSR_FD_*`): 1 = `TYPE`, 2 = `LINK_ID`, 3 = `ROUTER_ID`.

Router-LSA (`OSPFC_MSG_ROUTER_LINKS_FD_*`): 1 = `OPTIONS`, 2 = `NUM_LINKS`, 3 = `INFO`; and inside
one link entry: 1 = `LINK_ID`, 2 = `LINK_DATA`, 3 = `LINK_TYPE`, 4 = `COST`, 5 = `LINK_INFO`,
6 = `LINK_BW`, 7 = `LINK_DELAY`, 8 = `RESOURCE_CLASS`, 9 = `MPLS_STATUS`. Entries 6–9 are the MPLS/
traffic-engineering extension and have no RFC 2328 counterpart.

Network-LSA (`OSPFC_MSG_NETWORK_LINKS_FD_*`): 1 = `MASK`, 2 = `NUM_ROUTERS`.

Summary-LSA and ASBR-summary-LSA (`OSPFC_MSG_SUMMARY_LINKS_FD_*`,
`OSPFC_MSG_ASBR_SUMMARY_LINKS_FD_*`): 1 = `MASK`, 2 = `TOS`, 3 = `COST`.

AS-external-LSA (`OSPFC_MSG_AS_EXTERNAL_LINKS_FD_*`): 1 = `MASK`, 2 = `TOS`, 3 = `TYPE`,
4 = `COST`, 5 = `FORWARDING_ADDRESS`, 6 = `ROUTE_TAG`.

---

## 3. `ospf_v2` — root process state table

3 states, all in one `FSM_BLOCK_SWITCH`. **VERIFIED** `[v2.c]` (FSM block read line by line).

| # | state | kind |
|---|---|---|
| 0 | `Init` | unforced |
| 1 | `Idle` | unforced |
| 2 | `Import_rte_table` | unforced |

Transition conditions (the exact C expressions, in the order the FSM evaluates them):
**VERIFIED** `[v2.c]`

| macro | condition |
|---|---|
| `MESSAGE_RECEIVED` | `op_intrpt_type() == OPC_INTRPT_STRM` |
| `FAILURE_OR_RECOVERY` | type is `OPC_INTRPT_FAIL` or `OPC_INTRPT_RECOVER` |
| `IP_NOTIFICATION` | type is `OPC_INTRPT_REMOTE` **and** the import/export flag ≠ IMPORT **and** code == 0 |
| `IMPORT_TABLE` | type is `OPC_INTRPT_REMOTE` **and** the flag == IMPORT **and** code == `IP_IMPORT_TABLE` |
| `SPF_CALC` | type is `OPC_INTRPT_PROCESS` **and** code == `OSPFC_SPF_CALC_CODE` (60) |

| from | order | condition | to | action |
|---|---|---|---|---|
| `Init` | 0 | `IMPORT_TABLE` | `Import_rte_table` | — |
| `Init` | 1 | `IP_NOTIFICATION` | `Idle` | `ospf_notif_process(proc_params_objid_arr)` |
| `Init` | 2 | default | `Init` | — |
| `Idle` | 0 | `MESSAGE_RECEIVED` | `Idle` | `ospf_pkt_to_process_forward()` |
| `Idle` | 1 | `FAILURE_OR_RECOVERY` | `Idle` | `ospf_fail_recover()` |
| `Idle` | 2 | `SPF_CALC` | `Idle` | `ospf_lsa_spf_calc_schedule(process_data_array[0].ospf_router_ptr)` |
| `Import_rte_table` | — | forced default | `Import_rte_table` | — (self loop) |

Behavioural notes, all **VERIFIED** `[v2.c]`:

- While in `Init`, any packet arriving on a stream is **destroyed** and a trace line is written under
  the trace tag `ospf_message`. OSPF is not yet active; nothing is queued.
- `Init → Init` on the default condition is how the model re-enters `Init` after a failure/recovery
  interrupt; the heavy initialisation is guarded by `op_intrpt_type() == OPC_INTRPT_BEGSIM` so it
  happens exactly once.
- `Import_rte_table` disables failure and recovery interrupts on entry
  (`op_intrpt_disable(OPC_INTRPT_FAIL, 0, OPC_FALSE)` and the same for `OPC_INTRPT_RECOVER`) and then
  does nothing for the rest of the run: when the simulation attribute says the routing table is
  imported from a file, OSPF is inert.
- The `SPF_CALC` path exists **only for MPLS**: the comment in the file says the root process is
  interrupted with code 60 only by MPLS after an LSP change, and OPNET then schedules a calculation
  for process index 0 on the assumption that process 0 is the core OSPF process. Our implementation
  must reproduce "MPLS can only trigger process 0".

Root-process state variables worth porting **VERIFIED** `[v2.c]`: `module_data`
(`OspfT_Module_Data`), `process_data_array` + `as_count`, `ospf_my_proc_reg_handle`,
`ospf_my_prohandle`, `ospf_my_params_objid`, `intf_process_index_array` (per IP interface index, an
array of process indices — an interface may run one v2 process and several v3 processes),
`intf_process_count_array` (its sizes), `num_ospf_ifaces`, `event_info` (`OspfT_Event`, the
parent→child hand-over), `convg_handle`, `ospf_message_src_addr`, `ospf_message_ici_ptr`,
`ospf_router_ip_outstrm`, `routing_table_file_ptr`, `lsdb_export_time_lptr`,
`ospf_rte_table_export_time_lptr`, `intf_missing_rows_flag`, `subintf_missing_rows_flag` (one-shot
flags so that the "rows missing from the interface table" log is written at most once).

---

## 4. `ospf_process` — per-process state table

2 states. **VERIFIED** `[proc.c]` (FSM block read line by line).

| # | state | kind |
|---|---|---|
| 0 | `Init` | unforced |
| 1 | `Idle` | unforced |

Conditions **VERIFIED** `[proc.c]`:

| macro | condition |
|---|---|
| `OSPF_START` | `op_intrpt_code() == OSPFC_START` (150) — may arrive as a process interrupt from the root, or as a self interrupt if the node failed before the OSPF start time |
| `EXT_ROUTE` | type `OPC_INTRPT_PROCESS` and code `IPC_EXT_RTE_REMOTE_INTRPT_CODE` |
| `MESSAGE_RECEIVED` | type `OPC_INTRPT_STRM` |
| `FAILURE_OR_RECOVERY` | type `OPC_INTRPT_FAIL` or `OPC_INTRPT_RECOVER` |
| `ROUTING_TABLE_CALC` | (type `OPC_INTRPT_SELF` **or** `OPC_INTRPT_PROCESS`) and code `OSPFC_SPF_CALC_CODE` |

| from | order | condition | to | action |
|---|---|---|---|---|
| `Init` | 0 | `OSPF_START` | `Idle` | `ospf_process_start()` |
| `Init` | 1 | `EXT_ROUTE` | `Init` | `ospf_intrpt_info_store()` |
| `Init` | 2 | default | `Init` | — |
| `Idle` | 0 | `EXT_ROUTE` | `Idle` | `ospf_ext_route(OPC_NIL)` |
| `Idle` | 1 | `MESSAGE_RECEIVED` | `Idle` | `ospf_message_received()` |
| `Idle` | 2 | `FAILURE_OR_RECOVERY` | `Idle` | `ospf_failure_recovery()` |
| `Idle` | 3 | `ROUTING_TABLE_CALC` | `Idle` | `ospf_routing_table_calc()` |

Key behaviour **VERIFIED** `[proc.c]`:

- A redistribution interrupt that arrives **before** OSPF has started is not dropped and not
  processed: `ospf_intrpt_info_store()` takes the ICI off the interrupt and appends it to the state
  variable `ospf_intrpt_info_cache_lptr`. The cache is replayed when the process starts. An
  implementation that drops early redistributions will differ at `Start Time`.
- Note the asymmetry: `Idle` has **no** `OSPF_START` arc, so a second start interrupt in `Idle` is
  silently ignored (no transition matches, and the FSM's default behaviour applies).
- Process-level state variables: `module_memory_ptr`, `my_process_params_ptr`,
  `ospf_message_src_addr`, `ospf_message_ici_ptr`, `ospf_router_ip_outstrm`,
  `ospf_ip_dyn_rte_info_ptr`, `ospf_intrpt_info_cache_lptr`.

### 4.1 Receive path and header check

`ospf_message_received()` → `ospf_root_message_dispatch(message, intf_addr, is_dest_multicast)`,
which first calls `ospf_rcvd_pkt_header_check(pkt, rcv_intf_addr)`; that function returns the
`OspfT_Interface*` the packet arrived on, or NIL if the packet must be discarded, and on a mismatch
writes the log via `ospf_pkt_header_mismatch_log(intf_addr_str, nbr_addr_str)`. Dispatch is then by
the `type` field to one of five handlers: **VERIFIED** `[proc.c]` (procedure declarations and
dispatch read):

| type | handler |
|---|---|
| 1 Hello | `ospf_hello_message_rcvd(msg, intf_addr)` |
| 2 Database Description | `ospf_dbase_desc_message_rcvd(msg, intf_addr)` |
| 3 LS Request | `ospf_link_state_request_message_rcvd(msg, intf_addr)` |
| 4 LS Update | `ospf_link_state_update_message_rcvd(msg, intf_addr, is_dest_multicast)` |
| 5 LS Ack | `ospf_link_state_ack_message_rcvd(msg, intf_addr)` |

`ospf_router_interface_find(intf_addr)` maps the receiving IP interface address to the
`OspfT_Interface`. **VERIFIED** `[proc.c]`.
