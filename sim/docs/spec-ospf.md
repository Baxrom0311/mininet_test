# spec-ospf — OPNET Modeler 14.5 OSPFv2 (`ospf_v2` / `ospf_process` / `ospf_interface_v2` / `ospf_neighbor_v2`)

Behaviour specification for a from-scratch NetLab `ospf` module, written from a study of the real
OPNET 14.5 standard model library on this machine (`~/opnet_std/std/ospf/`, `~/opnet_std/std/include/`).
Everything below is a paraphrase in our own words; no OPNET text, code, comment or model file is
reproduced. Identifier names (states, events, attributes, statistics, packet fields, constants) are
kept verbatim, because our implementation must expose the same names — that is a fact about the
interface we have to reproduce, not copied prose. The same applies to the short literal strings of
the log, trace and error messages in §15: they are observable outputs an acceptance test may match
on, so they are recorded as data. Descriptive prose from OPNET's comments and attribute help text is
**always** paraphrased, never quoted.

The reader is an engineer who will implement OSPFv2 in C++23 on the NetLab process/FSM engine
(`sim/docs/process.md`) without ever looking at OPNET.

**Status**: all 19 sections are written, and §20 holds the corrections the wave-4 implementation of `sim/modules/ospf` found and verified against the same sources; §6.18, §8.12, §8.14 and the acceptance tests 14, 24 and 39 cannot be implemented from this document without it. §16 lists the deliberate simplifications OPNET makes
versus RFC 2328, §17 says how the module plugs into `process`/`ip`/`netmodel` and which `op_*` KPs
are still missing, §18 is 75 numbered acceptance tests each with an expected number, and §19 is the
honest list of everything that could not be verified from the extracted sources — read §19 before
trusting any single number.

**Independently fact-checked** against `~/opnet_std/std/` by a second reader who was not the
author. Everything in §§1–4, the FSM tables and transition orders of §5–§6, the packet-format field
sizes of §7, the LSA constants and formulas of §8, the SPF machinery of §9, the attribute defaults
of §12 and the trace/log/warning strings of §15 was re-read at the cited site and confirmed. The
review added §5.13 and §6.22 (the two state/event dispatch tables that sit in front of both FSMs
and that the first draft missed entirely), corrected the simulation-efficiency defaults in §12.1,
the synthetic stub-LSA identity in §9.3, the external-route lookup in §10.6, the database-summary
stub gate in §6.6, the MPLS-registration nesting in §6.10, the DD header three-way branch in
§6.18, the purge list set in §8.14, the next-hop derivation in §9.9, the statistics mechanisms in
§14.2, the trace-tag list in §15.4, and the arithmetic of acceptance tests 33 and 38. Each of those
is marked in place.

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
   parameter passing is done through C structures handed over on process invocation. The only ICI
   OSPF sends is IP's, and its exact name is **`inet_encap_req`** (not `ip_encap_req`): §6.14 lists
   the attributes it sets. Inbound it reads the ICI IP attached to the datagram, and redistribution
   arrives on an ICI owned by IP.
   **VERIFIED** `[defs.h] [nbr.ex] [intf.ex]`, directory listing of `~/opnet_std/std/ospf/`.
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
20. Corrections from the implementation (read this before §6.18, §8.12, §8.14 and §18)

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
- reads `IP Routing Table Export/Import` (a simulation attribute) once, caching it in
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
  has anything other than exactly one row** (the message is `OSPF has none or too many
  parameters.`);
- for each row of `Processes`: reads `Process Tag` (a string, mapped to an integer index by
  `ip_ospf_process_tag_index_get`), `Instance ID`, `VRF Name` and `Version`, creates the
  `OspfT_Router`, creates the OSPF routing table bound to that VRF, and publishes in the registry
  one `IpT_Rte_Info` per process under the key `"routing information <tag>"` plus a pointer to the
  router ID under `"router id <index>"` — note that both keys are built with
  `sprintf("\"routing information %d\"", tag)` and `sprintf("\"router id %d\"", index)`, so the key
  string **itself contains the double quotes**, and the first `%d` is the process *tag* while the
  second is the process *index*. **VERIFIED** `[v2.c]` lines 2950–2956;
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
bits of the OSPF Options byte). **VERIFIED** `[const.h]`. Two more option bits live in
`include/ospf_MANET.h` and are used by the v2 **receive** path even though only MANET sets them:
`OSPFC_MSG_LLS_SET = 1<<9` and `OSPFC_MSG_DIFF_SET = 1<<10`. A Hello with the LLS bit arriving on a
non-MANET interface, or without it on a MANET interface, is dropped with a warning (§15.4).
**VERIFIED** `include/ospf_MANET.h` lines 20–21, `[proc.c]` `ospf_hello_message_rcvd`. The same
header holds `HSN_MAX = 65536` and `OSPFC_MDR_ROUTER_TLV_TYPE = 15`.

Router-type constants that exist in `[const.h]` but are not referenced anywhere in the v2 sources:
`OSPFC_ROUTER_TYPE_INTERNAL = 1<<0`, `OSPFC_ROUTER_TYPE_AREA_BORDER = 1<<1`,
`OSPFC_ROUTER_TYPE_BACKBONE = 1<<2`. **VERIFIED** `[const.h]` and a directory-wide grep that finds
no use of them.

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

| type | handler | specified in |
|---|---|---|
| 1 Hello | `ospf_hello_message_rcvd(msg, intf_addr)` | §6.17 |
| 2 Database Description | `ospf_dbase_desc_message_rcvd(msg, intf_addr)` | §6.18 |
| 3 LS Request | `ospf_link_state_request_message_rcvd(msg, intf_addr)` | §6.19 |
| 4 LS Update | `ospf_link_state_update_message_rcvd(msg, intf_addr, is_dest_multicast)` | §6.20, §8.12 |
| 5 LS Ack | `ospf_link_state_ack_message_rcvd(msg, intf_addr)` | §6.21 |

`ospf_router_interface_find(intf_addr)` maps the receiving IP interface address to the
`OspfT_Interface`. **VERIFIED** `[proc.c]`.

---

## 5. `ospf_interface_v2` — interface FSM, DR/BDR election, Hello protocol

### 5.1 Two different "state" notions — do not conflate them

OPNET keeps **two** state variables per interface and our port must keep both:

- the **FSM state** of the `ospf_interface_v2` process model: 8 states, including two
  housekeeping states (`Init`, `Calc DR`) that are not OSPF protocol states;
- the **operational state** `OspfT_Interface.oper_state` of type `OspfT_Interface_State`
  (7 values, §2.5), which is what Hello packets, router-LSA origination and the statistics read.

They are kept in step by `ospf_interface_state_change(new_state)`, called from the enter
executive of each FSM state that corresponds to a protocol state.
**VERIFIED** `[intf.c]` (FSM block lines 2583–3040 read in full; `ospf_interface_state_change`
read in full).

`OspfC_Interface_State_Loopback` exists in the enumeration but **no FSM state maps to it and
nothing ever assigns it** — OPNET does not model the OSPF Loopback interface state, and therefore
does not model the `Loop_Ind` / `Unloop_Ind` events either, even though both enumerants exist.
**VERIFIED** `[intf.c]` (no occurrence of `Loop_Ind`, `Unloop_Ind` or `State_Loopback` outside the
`[defs.h]` enum; a grep over the whole `ospf/` directory finds no assignment).

### 5.2 Interface FSM state table

**VERIFIED** `[intf.c]`, FSM block read line by line.

| # | FSM state name | kind | `oper_state` set on entry | other entry actions |
|---|---|---|---|---|
| 0 | `Down` | unforced | `Down` (only if the event really was `Intf_Down`) | see §5.5 |
| 1 | `Point-to-Point` | unforced | `Pt_To_Pt` | — |
| 2 | `DR Other` | unforced | `DR_Other` | leave the AllDRRouters group, but **only if** `oper_state` was not already `DR_Other` |
| 3 | `Waiting` | unforced | `Waiting` | arm the wait timer (§5.8) |
| 4 | `Calc DR` | **forced** | — (nothing) | run the DR election, then classify this router as DR / Backup / Other into the temporary variable `router_dr_status` |
| 5 | `DR` | unforced | `DR` | join the AllDRRouters group |
| 6 | `Backup` | unforced | `Backup` | join the AllDRRouters group |
| 7 | `Init` | **forced**, no label | — | read the invoke-info from argument memory, run `ospf_interface_sv_init` (§5.11–5.12), join **both** AllSPFRouters and AllDRRouters |

Note the asymmetry that is easy to get wrong: in state 7 (`Init`) the interface joins
**AllDRRouters as well as AllSPFRouters**; `DR Other` then leaves AllDRRouters again, and `DR` /
`Backup` re-join it. Entering `Down` from `DR Other` re-joins AllDRRouters so that the interface is
in the same group membership it had at `Init`; the comment there gives the reason as leaving the
interface in a known-good condition for a later recovery.
**VERIFIED** `[intf.c]` states 0, 2, 5, 6, 7 enter executives.

### 5.3 Transition conditions (exact predicates)

Before any of these are evaluated, the event has to reach the FSM at all. It does not always: a
7x7 state/event dispatch table sits in front of the interface process and decides, per
(operational state, event) pair, whether to invoke the FSM, to do nothing, or to warn. **Read
§5.13 first** — several "there is no arc for that" statements below are really "the table
suppresses it".

**VERIFIED** `[intf.c]` lines 93–107.

| macro | predicate |
|---|---|
| `INTERFACE_UP` | current event == `Intf_Up` |
| `INTERFACE_DOWN` | current event == `Intf_Down` |
| `NEIGHBOR_CHANGE` | current event == `Nbr_Change` |
| `PT_TO_PT` | `interface_type` is `Pt_To_Pt` **or** `Pt_To_Multi_Pt` |
| `DR_ELIGIBLE` | `interface_type` is `MANET` **or** `router_priority > 0` |
| `MANET_INTF` | `interface_type` is `MANET` |
| `BACKUP_SEEN` | current event == `Bkup_Seen`; **and as a side effect cancels the wait timer** |
| `WAIT_TIMER` | `op_intrpt_type() == OPC_INTRPT_SELF` — i.e. *any* self interrupt counts as the wait timer, because the wait timer is the only self interrupt this process ever schedules |
| `DR` / `BACKUP` / `DR_OTHER` | `router_dr_status` equals `Dr` / `Backup` / `Other` |

`BACKUP_SEEN` is **not a pure predicate**: the function it calls cancels the pending wait timer when
the event is `Bkup_Seen`. Our FSM engine must therefore evaluate this condition at most once per
transition evaluation, or the cancel must be moved into the transition's action.
**VERIFIED** `[intf.c]` `ospf_interface_event_backup`.

### 5.4 Interface transition table

Order matters: the FSM evaluates the init condition first, then each test condition in order, and
takes the first that is true. **VERIFIED** `[intf.c]`.

| from | ord | condition | to | OPNET transition label |
|---|---|---|---|---|
| `Down` | 0 | `INTERFACE_UP && PT_TO_PT` | `Point-to-Point` | tr_0 |
| `Down` | 1 | `INTERFACE_UP && !PT_TO_PT && !DR_ELIGIBLE` | `DR Other` | tr_1 |
| `Down` | 2 | `INTERFACE_UP && !PT_TO_PT && DR_ELIGIBLE` | `Waiting` | tr_2 |
| `Point-to-Point` | — | `INTERFACE_DOWN` (only arc) | `Down` | tr_3 |
| `DR Other` | 0 | `INTERFACE_DOWN` | `Down` | tr_8 |
| `DR Other` | 1 | `NEIGHBOR_CHANGE` | `Calc DR` | tr_4 |
| `Waiting` | 0 | `(BACKUP_SEEN \|\| WAIT_TIMER) && !MANET_INTF` | `Calc DR` | tr_12 |
| `Waiting` | 1 | `INTERFACE_DOWN` | `Down` | tr_11 |
| `Waiting` | 2 | `WAIT_TIMER && MANET_INTF` | `DR Other` | tr_20 |
| `Calc DR` | 0 | `DR` | `DR` | tr_6 |
| `Calc DR` | 1 | `DR_OTHER` | `DR Other` | tr_5 |
| `Calc DR` | 2 | `BACKUP` | `Backup` | tr_9 |
| `DR` | 0 | `NEIGHBOR_CHANGE` | `Calc DR` | tr_7 |
| `DR` | 1 | `INTERFACE_DOWN` | `Down` | tr_13 |
| `Backup` | 0 | `INTERFACE_DOWN` | `Down` | tr_14 |
| `Backup` | 1 | `NEIGHBOR_CHANGE` | `Calc DR` | tr_10 |
| `Init` | — | forced default | `Down` | tr_60 |

Consequences an implementor must reproduce:

- A **point-to-point or point-to-multipoint** interface never runs the election and never leaves
  `Point-to-Point` except to `Down`. `Nbr_Change` on such an interface is simply dropped.
- `Down` has **no self-arc**: an `Intf_Down` event while already in `Down` matches nothing.
- The only way to reach `DR`/`Backup`/`DR Other` is through the forced state `Calc DR`, so **every
  DR/BDR change runs the full election**; there is no cached "I am still DR" shortcut.
- A broadcast interface with `router_priority == 0` goes `Down → DR Other` **directly** and never
  enters `Waiting`, so it never runs the election from its own side. **VERIFIED** `[intf.c]` tr_1.
- `MANET` interfaces leave `Waiting` for `DR Other` on the wait timer and use a completely different
  (MDR/BMDR) election; this document does not specify MANET, see §19.

### 5.5 `Down` enter executive (interface teardown), in order

Executed only when the triggering event really is `Intf_Down` (entry from `Init` runs nothing).
**VERIFIED** `[intf.c]` state 0 enter executive, read in full.

```
if event == Intf_Down:
    if oper_state == DR_Other:  rejoin AllDRRouters group    # restore Init-time membership
    oper_state := Down                                       # via state_change()
    dr_id := 0.0.0.0 ; dr_intf_addr := 0.0.0.0
    backup_dr_id := 0.0.0.0 ; backup_dr_intf_addr := 0.0.0.0
    prev_dr_id := 0.0.0.0
    cancel hello timer
    cancel wait timer
    cancel network-LSA regeneration timer
    cancel (v3) intra-area-prefix-DR-LSA and link-LSA regeneration timers
    while delayed_ack_list non-empty: pop head, destroy the LSA header   # delayed acks are lost
    for every neighbour on this interface: invoke it with event Kill_Nbr
```

### 5.6 `Down` exit executive — first Hello, with jitter

**VERIFIED** `[intf.c]` state 0 exit executive.

```
if (IP interface is connected) and (not passive_mode):
    hello_timer := schedule_call(now + Uniform(0, 0.1) s, ospf_interface_hello_timer_set)
intra_area_prefix_lsa_originated := false ; link_lsa_originated := false   # unconditional
(MANET only) MDR_status := 0 ; HSN := 0 ; hello_cnt := 0 ;
             schedule_MDRNeighborChange := 0
```

The two `*_lsa_originated` flags are only ever *read* on the v3 paths, but they are cleared here
**unconditionally** — the assignment is outside any version test. **VERIFIED** `[intf.c]` state 0
exit executive.

So the **first** Hello on an interface coming up is sent at a uniform random offset in
**[0, 0.1) s**, and subsequent Hellos use a different jitter rule (§5.7). An interface that is
`passive_mode` (attribute `Silent Mode`) or whose IP interface is unconnected sends **no Hello at
all** but still runs the rest of the FSM. **VERIFIED** `[intf.c]`.

### 5.7 Hello timer

`ospf_interface_hello_timer_set` is a *call* interrupt handler (not a self interrupt), so it runs in
the interface process's context without going through the FSM. **VERIFIED** `[intf.c]`.

```
if sim-efficiency disabled  or  (now + hello_interval) < Ospf_Stop_Time:
    (MANET-only MDR bookkeeping, omitted here)
    hello_pk := ospf_message_hello_create(interface)
    ospf_interface_hello_message_send(interface, hello_pk)
    hello_timer := schedule_call(now + hello_interval + Uniform(0, hello_interval/10),
                                 ospf_interface_hello_timer_set)
```

Two facts to carry over exactly:

1. **Hello jitter is `hello_interval + U(0, hello_interval/10)`**, i.e. the mean Hello period is
   `1.05 × hello_interval`, never exactly `hello_interval`. With the default 10 s the mean period is
   10.5 s. An implementation that sends Hellos exactly every 10 s will diverge from OPNET's
   convergence times. **VERIFIED** `[intf.c]`.
2. If the simulation attribute `OSPF Sim Efficiency` is enabled, Hello generation **and the timer
   reschedule** stop as soon as `now + hello_interval >= Ospf_Stop_Time`; the timer is not
   rearmed, so the interface goes quiet for the rest of the run. **VERIFIED** `[intf.c]`.

**Where the Hello goes** (`ospf_interface_hello_message_send`, **VERIFIED** `[intf.ex]` lines
483–640, read in full):

| interface type | destination |
|---|---|
| `Virtual_Link` | **unicast** to `interface.neighbor_interface_addr` |
| `Pt_To_Pt`, `Broadcast`, `MANET` | `224.0.0.5` (AllSPFRouters), with `multicast_major_port` and `out_intf_index` set to the interface index |
| `Non_Broadcast`, `Pt_To_Multi_Pt` | **successive unicasts**: one `op_pk_copy` of the Hello per neighbour on the interface's neighbour list, each sent through `ospf_neighbor_message_send(..., rxmt_message = false)`, and the original packet destroyed. One `ospf_message_hello` trace line reports how many unicasts went out of which interface (`msg::hello_successive_unicasts`) |

Note that a broadcast interface sends its **Hello** to `224.0.0.5` whatever its state, while its
LS Updates and LS Acks go to `224.0.0.6` when it is `DR Other` (§8.15). Note also that the NBMA
path unicasts to **every** neighbour on the list, including ones in `Down`.

### 5.8 Wait timer

**VERIFIED** `[intf.c]` `ospf_interface_wait_timer_set`.

```
if not MANET:  wait_timer := schedule_self(now + router_dead_interval + Uniform(0, 1.0))
else:          wait_timer := schedule_self(now + 10*hello_interval  + Uniform(0, 1.0))
```

Note the extra `U(0,1)` second: OPNET's wait time is `RouterDeadInterval + U(0,1)`, not exactly
`RouterDeadInterval`. It is a **self** interrupt (that is why `WAIT_TIMER` is just
"type == self"). **VERIFIED** `[intf.c]`.

### 5.9 DR/BDR election — exact algorithm

`ospf_interface_dr_elect()`, run in the forced state `Calc DR`. **VERIFIED** `[intf.c]`, read in
full (lines 680–1055). Written below in our own words as pseudocode. `R` = this router.

**Candidate filter** (`ospf_interface_dr_choose(list, exclude, want_backup)`) — a neighbour is a
candidate only if **all** of:

1. `neighbour state >= Two_Way`;
2. `neighbour priority > 0`;
3. when choosing the Backup DR: the neighbour does **not** declare itself DR
   (`nbr.router_id != nbr.dr_id`);
4. when choosing the Backup DR and `exclude != invalid`: `nbr.router_id != exclude`.

Within the survivors, "declares itself" wins over "does not declare itself", and among equals the
higher priority wins, ties broken by the **numerically larger router ID** (the router ID is
compared as a 32-bit integer, so this is the usual "highest router ID"):

```
choose(list, exclude, want_backup):
    must_declare := not want_backup          # for DR we initially require self-declaration
    best_prio := 0 ; best := nil
    for nbr in list (list order):
        if not candidate(nbr): continue
        declared := want_backup ? (nbr.backup_dr_id == nbr.router_id)
                                : (nbr.dr_id        == nbr.router_id)
        if declared:
            if not must_declare:             # first self-declaring candidate seen
                best_prio := nbr.prio ; best := nbr
            must_declare := true             # from now on only self-declaring candidates count
        else if must_declare:
            continue
        if nbr.prio > best_prio  or (nbr.prio == best_prio and int(nbr.router_id) > int(best.router_id)):
            best_prio := nbr.prio ; best := nbr
    return best                              # may be nil
```

**VERIFIED** `[intf.c]` `ospf_interface_dr_choose`, read in full. Note that the list is walked in
insertion order and the comparison is strict `>`, so with a stable neighbour-list order the result
is deterministic. Our port must keep the neighbour list in the same insertion order (§17).

**Election proper:**

```
dr_elect():
    self_id    := router.router_id
    self_prio  := interface.router_priority
    self_addr  := interface.interface_address
    self_ifnum := interface.interface_num
    old_dr        := interface.dr_id
    old_backup_dr := interface.backup_dr_id

    # ---- step 2: Backup DR ----
    self_declares := (interface.backup_dr_id == self_id)
    cand := choose(neighbours, invalid, want_backup=true)
    if cand == nil and self_prio == 0:
        return                                  # ABANDON the whole election, nothing changes
    if cand == nil:
        best_backup := (self_id, self_addr, self_ifnum)
    else:
        best_declares := (cand.router_id == cand.backup_dr_id)
        if best_declares == self_declares:      # the two agree: both claim it, or neither does
            best_backup := better_of_by(prio, then int(router_id))  of {self, cand}
        else:
            best_backup := (self_declares and self_prio > 0) ? self : cand

    # ---- step 3: DR ----
    self_declares := (interface.dr_id == self_id)
    cand := choose(neighbours, invalid, want_backup=false)
    if cand == nil and not self_declares:  best_dr := best_backup        # promote the Backup DR
    elif cand == nil and self_declares:    best_dr := self
    elif not self_declares or self_prio < cand.prio:   best_dr := cand
    else:   best_dr := better_of_by(prio, then int(router_id)) of {self, cand}

    # ---- step 4: one re-run if R's own role changed ----
    if (best_dr != old_dr            and (self_id == old_dr        or self_id == best_dr)) or
       (best_backup != old_backup_dr and (self_id == old_backup_dr or self_id == best_backup)):
        cand := choose(neighbours, invalid, want_backup=true)
        if cand != nil and best_dr == self_id:
            best_backup := cand                 # R is DR, so R cannot also be Backup DR
        elif cand != nil:
            ... same comparison as step 2, but with self_declares := (best_backup == self_id) ...
        else:
            best_backup := (self_prio > 0) ? self : (0.0.0.0, 0.0.0.0, ifnum = -1)
        ... then repeat step 3 verbatim, with self_declares := (best_dr == self_id) ...

    # ---- tie collapse ----
    if best_dr == best_backup:  best_backup := (0.0.0.0, 0.0.0.0, ifnum = -1)

    interface.dr_id, dr_intf_addr, dr_intf_id                      := best_dr
    interface.backup_dr_id, backup_dr_intf_addr, backup_dr_intf_id := best_backup

    # ---- steps 6 and 7, one pass over the neighbours ----
    for nbr in neighbours:
        if nbr.priority == 0 and interface_type == Non_Broadcast:
            invoke nbr with Start
        if nbr.state >= Two_Way and (best_dr != old_dr or best_backup != old_backup_dr):
            invoke nbr with Adj_OK
    prev_dr_id := old_dr
```

Points that differ from a naive RFC 2328 §9.4 reading and must be copied exactly:

- **The election is abandoned entirely** (no state variables written, no neighbour invoked, and the
  FSM's `router_dr_status` is then computed from the *unchanged* `dr_id`/`backup_dr_id`) when no
  neighbour is eligible for Backup DR **and** this interface's own priority is 0. **VERIFIED**
  `[intf.c]`.
- Step 4 is run at most **once**, not iterated to a fixed point. **VERIFIED** `[intf.c]`.
- The election stores not only the DR/BDR router IDs but also their **interface addresses and
  interface indices** (`dr_intf_addr`, `dr_intf_id`, `backup_dr_intf_addr`, `backup_dr_intf_id`);
  the router-LSA's transit-link entry is built from `dr_intf_id` / `dr_intf_addr`, so our port must
  carry these two extra fields. A missing Backup DR is recorded as router ID `0.0.0.0`, address
  `0.0.0.0`, interface index `-1`. **VERIFIED** `[intf.c]`.
- Comparisons use the router ID **as a 32-bit integer**, i.e. `ip_address_to_int`. **VERIFIED**
  `[intf.c]`.

### 5.10 `ospf_interface_state_change` — when a router-LSA is originated

**VERIFIED** `[intf.c]`, read in full. The trigger condition is
`(old_state != new_state) || (dr_id != prev_dr_id)`, and there are two code paths:

| interface type | behaviour |
|---|---|
| `MANET` or `Pt_To_Pt` | **lazy origination**: cancel any pending LSA-generation event and schedule `ospf_lsa_lazy_generate` at `now + delay` with interrupt code `OSPFC_INTF_LSA_ORIGINATE_CODE` (1). `delay = 0.5 s` for MANET, **`delay = 0.0`** for point-to-point. |
| everything else | **immediate origination**: originate the area's router-LSA; if the new state is `DR`, also originate the network-LSA for this interface; then flood both into the area. |

The `Pt_To_Pt` lazy path with delay 0 is *not* the same as the immediate path: it is a separate
zero-delay interrupt, so it runs **after** the current interrupt finishes and it coalesces several
adjacency changes in the same instant into one router-LSA, because a pending event is cancelled and
rescheduled. Our port must model it as a zero-delay deferred call, not as an in-line call.
**VERIFIED** `[intf.c]`, and the identical rule in `[nbr.c]` `ospf_neighbor_state_change`.

The trace tag for the state-change line is `ospf_state`, and the line reports the interface
address and the two operational states (§15.4). It sits **inside** the two mutually exclusive
branches above, so a state change that the trigger condition rejects -- every
`DR Other -> Calc DR -> DR Other` self-loop with an unchanged DR -- writes no line.
**VERIFIED** `[intf.c]` 566 and 603, both inside their branch, with no trace outside them.

### 5.11 Interface attribute read and auto cost

`ospf_interface_info_read(objid)`. **VERIFIED** `[intf.c]`, read in full.

When the row is missing from the `Interface Information` table (`objid` invalid), **hard-coded
defaults** are used; these are the authoritative numeric defaults for our port:

| field | default when the row is missing |
|---|---|
| `area_id` | `0.0.0.0` |
| `hello_interval` | 10 (s) |
| `router_dead_interval` | 40 (s) |
| `transmit_delay` | 1.0 (s) |
| `retransmit_interval` | 5.0 (s) |
| `cost` | −1 (= auto calculate) |
| `router_priority` | 1 |
| `interface_type` | `Pt_To_Pt` |
| `passive_mode` | false |

**VERIFIED** `[intf.c]`.

Otherwise the attributes read are, with their exact names:
`Name`, `Area ID`, `Cost`, `Router Priority`, `Type`, `Silent Mode`, and under
`Timers` → child 0: `Hello Interval`, `Router Dead Interval`,
`Interface Transmission Delay`, `Retransmission Interval`. For NBMA and point-to-multipoint
interfaces the sub-table `Neighbor List` is read as well and becomes a list of statically
configured neighbours. **VERIFIED** `[intf.c]`.

**Auto cost formula.** **VERIFIED** `[intf.c]` `ospf_interface_sv_init`:

```
bandwidth_bps := ip_interface.user_metrics.bandwidth * 1000      # the IP attribute is in kbit/s
if interface.delay == -1: interface.delay := 10                  # units of 10 µs
interface.delay_seconds := interface.delay * 1e-5

if cost == OSPFC_COST_AUTO_CALCULATE (-1):
    cost := floor(reference_bandwidth / bandwidth_bps)
    if cost <= 0:    cost := 1
    if cost > 65535: cost := 65535
```

`reference_bandwidth` is in bit/s and is handed down from the root process in the invoke-info
(§1.1); it comes from the per-process `Reference Bandwidth` attribute (§12). The clamp at 65535 is
applied **only on the auto path** — an explicitly configured `Cost` is used as given and is not
clamped. **VERIFIED** `[intf.c]`.

A warning is raised (recoverable simulation error) for an unnumbered IP interface whose OSPF
interface type is anything other than `Pt_To_Pt`. **VERIFIED** `[intf.c]`.

### 5.12 Other interface state initialised at `Init`

**VERIFIED** `[intf.c]` `ospf_interface_sv_init`: `neighbor_list_ptr` = empty list,
`dr_id` = `backup_dr_id` = `0.0.0.0`, `oper_state` = `Down`, `prev_dr_id` = `0.0.0.0`,
`interface_address` / `interface_mask` / `mtu` taken from the IP interface (v4 family for v2),
`interface_num` = IP interface index, `intf_unnumbered`, `connected_link_objid`,
`supported_resource_class` and `iface_mpls_status` from the IP interface's MPLS info (0 when absent),
`previous_num_adj_nbr` = 0.

### 5.13 Event dispatch: `OspfI_Interface_Trans_Table`

`ospf_interface_invoke(interface, event)` does **not** invoke the FSM directly. It indexes a
7x7 table of handler functions by `(interface.oper_state, event)` — note that the index is the
**operational** state (§5.1), so the seven rows are the seven `OspfT_Interface_State` values, not
the eight FSM states — and calls whichever handler the cell holds.
**VERIFIED** `[intf.ex]` lines 66–145 (`OspfI_Interface_Trans_Table`) and 1152–1180
(`ospf_interface_invoke`), read in full.

Four handler kinds **VERIFIED** `[intf.ex]` lines 1182–1262:

| handler | what it does |
|---|---|
| `ospf_interface_process_invoke` | `op_pro_invoke` on the interface process with the event in argument memory — this is the **parent-invocation** path of §1.1, so `ospf_interface_current_event` reads it out of argument memory. Note it fills in **only** `interface_event`; the other four members of the `OspfT_Interface_Invoke_Info` it passes are an uninitialised stack struct, so no handler may read them on this path |
| `ospf_interface_process_interrupt` | `op_intrpt_schedule_process(proc_handle, now, event)` — a **zero-delay process interrupt** carrying the event as the interrupt *code*. This is the **direct-invocation** path of §1.1, so `ospf_interface_current_event` reads `op_intrpt_code()`. The FSM therefore runs in a **separate, later event at the same simulated time**, not re-entrantly inside the caller |
| `ospf_interface_event_suppress` | nothing at all; the FSM is not entered and no exit executive runs |
| `ospf_interface_wait_cancel_invoke` | cancel the wait timer, then `process_invoke` |
| `ospf_interface_undef_handler` | writes the warning `Invalid state/event combination: Event <e> received in state <s> in interface <addr>.` through `ospf_warn_error` and returns. Despite its comment it does **not** end the simulation |

The table, with `inv` = `process_invoke`, `int` = `process_interrupt`, `sup` = `event_suppress`,
`wci` = `wait_cancel_invoke`, `und` = `undef_handler`. **VERIFIED** `[intf.ex]`:

| `oper_state` \ event | `Intf_Up` | `Wait` | `Bkup_Seen` | `Nbr_Change` | `Loop_Ind` | `Unloop_Ind` | `Intf_Down` |
|---|---|---|---|---|---|---|---|
| `Down` | **inv** | und | und | sup | und | und | sup |
| `Loopback` | und | und | und | und | und | und | und |
| `Waiting` | sup | **wci** | **inv** | sup | sup | und | **inv** |
| `Pt_To_Pt` | sup | und | und | sup | und | und | **inv** |
| `DR_Other` | sup | und | und | **int** | und | und | **inv** |
| `Backup` | sup | und | und | **int** | und | und | **inv** |
| `DR` | sup | und | und | **int** | und | und | **inv** |

What this adds to §5.4, and what an implementor must reproduce:

- **`Nbr_Change` is deferred.** In `DR_Other`, `Backup` and `DR` the event becomes a zero-delay
  process interrupt. Several neighbours crossing the `Init` boundary in the same instant therefore
  queue several interrupts and the election runs once per interrupt, each time on the
  neighbour state as it stands when that interrupt is served — not once at the end. In `Waiting`
  the same event is **suppressed**, which is why a `Waiting` interface only ever leaves on
  `Bkup_Seen` or its own wait timer.
- **`Intf_Down` in `Down` and `Intf_Up` in every state but `Down` are suppressed**, which is the
  real mechanism behind §5.4's "`Down` has no self-arc".
- **`Nbr_Change` on a point-to-point interface is suppressed here**, not dropped by the FSM.
- The whole `Loopback` row and most of the `Loop_Ind`/`Unloop_Ind` column are `undef_handler`, which
  is the other half of §5.1's "the Loopback state is not modelled": reaching it would only produce
  a warning.
- `Wait` as an *event* has a cell (`wait_cancel_invoke` in `Waiting`) but no producer: the wait
  timer is a self interrupt, not an event (§5.8), so that cell is dead code in the v2 paths.
  **VERIFIED** by grep: no `ospf_interface_invoke (…, OspfC_Interface_Event_Wait)` call site exists.

The trace line emitted by `ospf_interface_invoke` before dispatch, under tag `ospf_event`, is
`On interface <addr> in state <state> invoked event <event>`. **VERIFIED** `[intf.ex]`.

---

## 6. `ospf_neighbor_v2` — neighbour FSM and database exchange

### 6.1 Neighbour FSM state table

10 FSM states; states 0–8 carry the 8 protocol states plus the forced decision state `DetAdj`, and
state 9 is the process bootstrap (confusingly also named `Init`, which is **not** the OSPF `Init`
state — that is FSM state 2). **VERIFIED** `[nbr.c]`, FSM block lines 850–1560 read in full.

| # | FSM state | kind | `nbr_state` set on entry | entry actions |
|---|---|---|---|---|
| 0 | `Down` | unforced | `Down` (only if the event really was a NEIGHBOR_DOWN event) | full teardown, §6.13 |
| 1 | `Attempt` | unforced | `Attempt` | — |
| 2 | `Init` | unforced | `Init` | cancel LSA-retransmission timer; clear LS-retransmission, database-summary and LS-request lists |
| 3 | `2-Way` | unforced | `Two_Way` | — |
| 4 | `DetAdj` | **forced** | — | nothing at all (the decision is made purely in the transition conditions) |
| 5 | `ExStart` | unforced | `Ex_Start` | §6.5 — become master, bump DD sequence number, send empty DD with I+M set |
| 6 | `Exchng` | unforced | `Exchange` | §6.6 — arm LSA-retransmission timer, build the database-summary list |
| 7 | `Loading` | unforced | `Loading` | §6.7 — send one LS-Request packet filled to the MTU |
| 8 | `Full` | unforced | `Full` | schedule a zero-delay call to purge MaxAge LSAs (§6.9) |
| 9 | `Init` (bootstrap) | **forced**, no label | — | read the invoke-info, record own Objid, run `ospf_neighbor_sv_init` |

### 6.2 Neighbour transition conditions

As on the interface (§5.13), a dispatch table sits in front of this FSM: `ospf_neighbor_invoke`
indexes an 8x13 table by `(nbr_state, event)` and only some cells actually enter the FSM. **Read
§6.22 before using the transition table below** — it is what decides whether an event is a
transition candidate at all.

**VERIFIED** `[nbr.c]` lines 63–83. `current_event` is a temporary variable refreshed in every
state's **exit** executive by `ospf_neighbor_current_event()` (§1.1), so the FSM's conditions read
the event that caused the *departure* from the state.

| macro | predicate |
|---|---|
| `HELLO_RECEIVED`, `START`, `TWO_WAY_RCVD`, `ONE_WAY_RCVD`, `NEG_DONE`, `EXCHG_DONE`, `ADJ_OK`, `BAD_LS_REQ`, `LOAD_DONE`, `SEQ_NUM_MIS`, `INACT_TIMER`, `LL_DOWN` | `current_event` equals the matching `OspfT_Neighbor_Event` enumerant |
| `NEIGHBOR_DOWN` | `current_event` is `Kill_Nbr` **or** `Inactive_Timer` **or** `Ll_Down` |
| `FORM_ADJ` | `ospf_neighbor_adj_eval(neighbour)` — §6.3 |
| `ADJ_RESET` | `SEQ_NUM_MIS \|\| BAD_LS_REQ` |
| `ADJ_TEARDOWN` | `ADJ_OK && !FORM_ADJ` |
| `REQ_PENDING` | the LS-request list is non-empty |
| `SIG_CHANGE` | interrupt type `OPC_INTRPT_PROCESS` and code `IPTEC_INTRPT_CODE_SIG_CHANGE` (MPLS/TE "significant bandwidth change" notification) |
| `LSA_REGENERATE` | the **action** `ospf_area_router_links_lsa_regenerate(area, 0)` |

### 6.3 `FORM_ADJ` — should an adjacency be formed?

`ospf_neighbor_adj_eval`. **VERIFIED** `[nbr.ex]` lines 1218–1272, read in full.

```
if interface_type in {Pt_To_Pt, Pt_To_Multi_Pt, Virtual_Link}: return true
if interface_type == MANET: return (nbr.state == Two_Way)
if router_id == interface.dr_id or router_id == interface.backup_dr_id: return true
if nbr.router_id == interface.dr_id or nbr.router_id == interface.backup_dr_id: return true
return false
```

So on a broadcast or NBMA network an adjacency is formed iff **either end** is the DR or the BDR —
exactly RFC 2328 §10.4 minus the "first adjacency on an NBMA network" subtleties.

### 6.4 Neighbour transition table

**VERIFIED** `[nbr.c]`.

| from | ord | condition | to | action on the arc | label |
|---|---|---|---|---|---|
| `Down` | 0 | `START` | `Attempt` | — | tr_23 |
| `Down` | 1 | `HELLO_RECEIVED` | `Init` | — | tr_24 |
| `Attempt` | 0 | `HELLO_RECEIVED` | `Init` | — | tr_25 |
| `Attempt` | 1 | `NEIGHBOR_DOWN` | `Down` | — | tr_143 |
| `Init` | 0 | `TWO_WAY_RCVD` | `DetAdj` | — | tr_26 |
| `Init` | 1 | `NEIGHBOR_DOWN` | `Down` | — | tr_144 |
| `2-Way` | 0 | `ADJ_OK` | `DetAdj` | — | tr_40 |
| `2-Way` | 1 | `ONE_WAY_RCVD` | `Init` | — | tr_74 |
| `2-Way` | 2 | `NEIGHBOR_DOWN` | `Down` | — | tr_147 |
| `DetAdj` | 0 | `FORM_ADJ` | `ExStart` | — | tr_66 |
| `DetAdj` | 1 | `!FORM_ADJ` | `2-Way` | — | tr_68 |
| `ExStart` | 0 | `NEG_DONE` | `Exchng` | — | tr_29 |
| `ExStart` | 1 | `ONE_WAY_RCVD` | `Init` | — | tr_76 |
| `ExStart` | 2 | `ADJ_TEARDOWN` | `2-Way` | `ospf_neighbor_adj_tear()` | tr_78 |
| `ExStart` | 3 | `NEIGHBOR_DOWN` | `Down` | — | tr_145 |
| `Exchng` | 0 | `EXCHG_DONE && REQ_PENDING` | `Loading` | — | tr_44 |
| `Exchng` | 1 | `ADJ_RESET` | `ExStart` | — | tr_50 |
| `Exchng` | 2 | `ONE_WAY_RCVD` | `Init` | — | tr_64 |
| `Exchng` | 3 | `EXCHG_DONE && !REQ_PENDING` | `Full` | — | tr_85 |
| `Exchng` | 4 | `ADJ_TEARDOWN` | `2-Way` | `ospf_neighbor_adj_tear()` | tr_87 |
| `Exchng` | 5 | `NEIGHBOR_DOWN` | `Down` | — | tr_149 |
| `Loading` | 0 | `ADJ_TEARDOWN` | `2-Way` | `ospf_neighbor_adj_tear()` | tr_46 |
| `Loading` | 1 | `LOAD_DONE` | `Full` | — | tr_58 |
| `Loading` | 2 | `ADJ_RESET` | `ExStart` | — | tr_70 |
| `Loading` | 3 | `ONE_WAY_RCVD` | `Init` | — | tr_72 |
| `Loading` | 4 | `NEIGHBOR_DOWN` | `Down` | — | tr_148 |
| `Full` | 0 | `ONE_WAY_RCVD` | `Init` | — | tr_80 |
| `Full` | 1 | `ADJ_RESET` | `ExStart` | — | tr_81 |
| `Full` | 2 | `ADJ_TEARDOWN` | `2-Way` | `ospf_neighbor_adj_tear()` | tr_83 |
| `Full` | 3 | `SIG_CHANGE` | `Full` (self) | `LSA_REGENERATE` | tr_136 |
| `Full` | 4 | `NEIGHBOR_DOWN` | `Down` | — | tr_146 |
| `Init` (9) | — | forced default | `Down` | — | tr_140 |

Differences from RFC 2328 figure 13 that are deliberate in OPNET and must be reproduced:

- There is **no `Attempt → Down` on a Hello timeout distinct from the inactivity timer**; `Attempt`
  leaves only on a Hello or on `NEIGHBOR_DOWN`.
- `Seq_Num_Mismatch` and `Bad_Ls_Req` are **merged** into the single predicate `ADJ_RESET`, so they
  have identical effect everywhere (`Exchng`, `Loading`, `Full` → `ExStart`).
- `Adj_OK` in `2-Way` goes through the forced `DetAdj`, so an `Adj_OK` that still evaluates
  `FORM_ADJ` false leaves the neighbour in `2-Way` (a loop through `DetAdj`) without running
  `adj_tear` — the tear-down action is on the arcs *out of* `ExStart`/`Exchng`/`Loading`/`Full` only.
- There is **no arc at all** for `Hello_Rcvd` in states `Init` and above, and the FSM is never
  even entered: the dispatch table of §6.22 routes that cell to `ospf_neighbor_inactive_reset`,
  which resets the inactivity timer (§6.8) and returns.
- Likewise, `Adj_OK` in `ExStart`, `Exchng`, `Loading` and `Full` does **not** reach the FSM
  directly: the table routes it to `ospf_neighbor_adj_reform`, which enters the FSM **only when
  `adj_eval` is false**. That is why `ADJ_TEARDOWN` (= `ADJ_OK && !FORM_ADJ`) is the only `Adj_OK`
  arc out of those four states — an `Adj_OK` that keeps the adjacency is swallowed one level above
  the FSM. §6.22.

### 6.5 `ExStart` enter executive — negotiation start

**VERIFIED** `[nbr.c]` state 5 enter executive, read in full.

```
nbr_state := Ex_Start                               # via state_change(), §6.10
cancel lsa_rxmt_timer if pending
clear ls_transmit_list
destroy and clear every header on dbase_sum_list    # these are deep copies, they must be freed
clear ls_request_list
master_status := true                               # always declare self master first
sequence_num  := sequence_num + 1
send DD(flags = INIT|MORE, body empty) to the neighbour, with retransmission armed
```

The initial DD sequence number is `Uniform(0, 1000000)` truncated to an integer, drawn once in
`ospf_neighbor_sv_init`. **VERIFIED** `[nbr.c]` `ospf_neighbor_sv_init`. Note that OPNET sets
`INIT|MORE` but **not** `MASTER` in the first DD: the master bit is `1<<0` and is simply not set
here, while `master_status` is tracked in the neighbour structure. **VERIFIED** `[nbr.c]`,
`[const.h]`.

### 6.6 `Exchng` enter executive — database summary list

**VERIFIED** `[nbr.c]` state 6 enter executive and `ospf_neighbor_dbase_summary_list`, read in full.

```
nbr_state := Exchange
cancel lsa_rxmt_timer if pending
next_rxmt_time := now + Uniform(0, 1.0) + interface.retransmit_interval
if sim-efficiency disabled or next_rxmt_time < Ospf_Stop_Time:
    lsa_rxmt_timer := schedule_call(next_rxmt_time, ospf_neighbor_lsa_rxmt)
    dbase_summary_list()
```

If simulation efficiency has cut in, **the database summary list is not even built**, so the
neighbour can never finish the exchange. That is intentional (the run is over), but an
implementation must reproduce the same "do nothing" behaviour or it will diverge on long runs.
**VERIFIED** `[nbr.c]`.

```
dbase_summary_list():
    area := interface.parent_area
    for each of the area's LSA lists, in this order:
        router_lsa_list, network_lsa_list, network_summary_lsa_list, asbr_summary_lsa_list,
        the ROUTER-WIDE as_external_lsa_list  -- SKIPPED ENTIRELY when area.type is
                                                 Stub or Totally_Stub,
        (v3 only) link_lsa_list, intra_area_prefix_lsa_list, inter_area_router_lsa_list
      for lsa in list (list order):
        if lsa.header.age == MaxAge (3600):
            ospf_neighbor_lsa_rxmt_add(nbr, lsa)        # goes on the retransmission list instead
        else:
            append a *copy of the LSA header* to dbase_sum_list
```

The database-summary list holds **deep copies of the 20-byte headers** (not the LSAs), which is why
every path that clears the list destroys each header. The retransmission list holds **pointers to
the LSAs themselves**. **VERIFIED** `[nbr.c]`.

Note the stub gate: in a `Stub` or `Totally_Stub` area the whole AS-external pass is skipped, so a
neighbour in such an area is never offered a type-5 header. That is the only place in the model
where stubbiness filters an LSA out of the database exchange — there is no filter in the flooding
path. **VERIFIED** `[nbr.c]` (`ospf_neighbor_dbase_summary_list`, the
`!(area_type == Stub || area_type == Totally_Stub)` guard).

### 6.7 `Loading` enter executive — the LS Request packet

**VERIFIED** `[nbr.c]` state 7 enter executive, read in full.

```
nbr_state := Loading
mtu_bits        := interface.mtu * 8
max_lsr_headers := (mtu_bits - ospf_message_lsr_header_size(version)) / 96      # integer division
if |ls_request_list| < max_lsr_headers: max_lsr_headers := |ls_request_list|
pk := ospf_message_lsr_create(nbr)
for i in 0 .. max_lsr_headers-1:
    h := ls_request_list[i]                      # read, NOT removed
    append h to the packet's "LSA_header_list"
    append h to nbr.pending_req                  # "I am waiting for this LSA"
set the size of field "LSA_header_list" to max_lsr_headers * 96 bits
send pk to the neighbour, with retransmission armed
```

Three facts to carry over:

1. OPNET puts the **whole 20-byte LSA header** into the packet's field list for convenience but
   **accounts for only 96 bits (12 bytes) per request entry** in the packet size, which is what RFC
   2328 says an LS-Request entry costs (type + Link State ID + Advertising Router). The field's
   logical size is overridden explicitly. **VERIFIED** `[nbr.c]`.
2. Requested headers are **copied, not removed** from `ls_request_list`; they are additionally
   tracked in `pending_req`. The request list is only emptied as the LSAs arrive.
   **VERIFIED** `[nbr.c]`.
3. Only **one** LS-Request packet is sent on entry to `Loading`, however long the request list is.
   The rest is driven by the retransmission timer and by arriving LS Updates.
   **VERIFIED** `[nbr.c]`.

### 6.8 Timers of the neighbour process

**VERIFIED** `[nbr.c]`, `[nbr.ex]`.

| timer | armed where | value | handler | cancelled by |
|---|---|---|---|---|
| inactivity (`inactive_timer`) | exit executive of `Down` (first arm) and `ospf_neighbor_inactive_reset` | `now + router_dead_interval` (no jitter) | `ospf_neighbor_inactive_timer_expire` → invoke self with `Inactive_Timer` | entering `Down` (unless the event *is* `Inactive_Timer`), and reset on every Hello |
| message retransmission (`rxmt_timer`) | `ospf_neighbor_message_send(..., rxmt_message = true)` | `now + Uniform(0,1.0) + interface.retransmit_interval` | `ospf_neighbor_message_rxmt` — resends the **stored copy of the last message** | entering `Down`; `ospf_neighbor_adj_tear()` |
| LSA retransmission (`lsa_rxmt_timer`) | `Exchng` enter executive, then re-armed by its own handler | `now + Uniform(0,1.0) + interface.retransmit_interval` | `ospf_neighbor_lsa_rxmt` — §6.11 | entering `Down`, `Init` or `ExStart` |

The inactivity timer has **two distinct entry points, and only one of them is guarded**:

- `ospf_neighbor_inactive_timer_start` (`[nbr.c]` 472-492), called from the `Down` **exit**
  executive (`[nbr.c]` 942), schedules at `now + router_dead_interval` with no simulation-
  efficiency test and no `Ospf_Stop_Time` test at all, and does not cancel anything first.
- `ospf_neighbor_inactive_reset` (`[nbr.ex]` 1318-1352), the `Hello_Rcvd` dispatch cell, cancels
  the pending timer and then re-arms it **only if** simulation efficiency is disabled or
  `now + router_dead_interval < Ospf_Stop_Time`.

So a neighbour that first leaves `Down` within RouterDeadInterval of `Ospf_Stop_Time` does get an
inactivity timer and is torn down at its expiry, even though no later Hello will re-arm one. The
inactivity timer carries **no jitter** — unlike the wait timer and the retransmission timers.
**VERIFIED** `[nbr.c]`, `[nbr.ex]`.

### 6.9 `Full` enter executive

**VERIFIED** `[nbr.c]` state 8 enter executive.

```
nbr_state := Full
schedule_call(now + 0, ospf_neighbor_max_age_lsa_handle)       # zero-delay, same simulated instant
```

`ospf_neighbor_max_age_lsa_handle` then does: *if no neighbour anywhere on this router is in
`Exchange` or `Loading`, purge every MaxAge LSA from the database* (`ospf_lsa_max_age_purge`). The
indirection through a zero-delay interrupt exists because reaching `Full` can happen inside
`ospf_area_flood`, and the purge must not run re-entrantly inside the flood.
**VERIFIED** `[nbr.c]`, and `ospf_neighbor_router_dbase_exchange_check` in `[nbr.ex]`.

### 6.10 `ospf_neighbor_state_change` — side effects

**VERIFIED** `[nbr.c]`, read in full. Three independent effects, evaluated in this order:

1. **Interface notification.** If the state crossed the `Init` boundary in either direction, i.e.
   `(old <= Init && new > Init) || (old > Init && new <= Init)`, the parent interface is invoked
   with `Nbr_Change` (for MANET only a flag `schedule_MDRNeighborChange` is set instead). This is
   the *only* producer of the interface FSM's `Nbr_Change` event in the non-MANET case.
   The comparison is on the **numeric order** of `OspfT_Neighbor_State` (§2.5), so "crossed the
   `Init` boundary" means crossed between `{Down, Attempt, Init}` and `{Two_Way … Full}`.
2. **Router-LSA origination.** If `new != old` and **either** of them is `Full`:
   - `Pt_To_Pt` (and MANET): schedule `ospf_lsa_lazy_generate` at `now + delay` with code
     `OSPFC_NBR_LSA_ORIGINATE_CODE` (2), `delay = 0` for Pt_To_Pt and `0.5 s` for MANET — but
     **only if no such event is already pending** (`!op_ev_valid(LSA_generation_event)`), and
     **never on a `Kill_Nbr` event** (the interface FSM handles that case);
   - all other interface types: originate the area's router-LSA immediately; if this neighbour is a
     virtual-link endpoint, also originate the router-LSA in the virtual link's **transit area**; if
     this interface is DR, also originate the network-LSA; then flood.
3. **MPLS/TE registration**, which is **not** an independent third effect: it is nested at the very
   end of effect 2's *immediate-origination* branch. So it runs only when `new != old`, one of them
   is `Full`, **and** the interface type is neither `Pt_To_Pt` nor `MANET`. On an MPLS-enabled
   interface it registers for significant-change notification on entering `Full` with a
   **significant change factor of 10.0** and deregisters on leaving `Full`. A point-to-point
   MPLS-enabled interface therefore **never registers at all**, so the `SIG_CHANGE` arc of §6.4 can
   only ever fire on a broadcast/NBMA/virtual interface. **VERIFIED** `[nbr.c]` lines 400–466 (the
   literal 10.0 is in the call, inside the `else` branch).

Trace tag: `ospf_state`; the line names the neighbour ID, old state, new state and the event name.

### 6.11 LSA retransmission (`ospf_neighbor_lsa_rxmt`)

**VERIFIED** `[nbr.ex]` lines 1400–1530, read in full.

```
next_rxmt_time := now + Uniform(0,1.0) + interface.retransmit_interval
if sim-efficiency enabled and next_rxmt_time >= Ospf_Stop_Time: return     # timer NOT re-armed
max_pk_size := interface.mtu * 8
lsa_index := 0 ; num_lsa := |ls_transmit_list|
while lsa_index < num_lsa:
    for ctr in lsa_index .. num_lsa-1:
        lsa := ls_transmit_list[ctr]
        if (now - lsa.timestamp) > interface.retransmit_interval:      # strict >
            if no packet open yet: open an LS Update packet
            else if size(pk) > max_pk_size - size_of(lsa): break       # MTU fit check
            if lsa.header.age != MaxAge: lsa.header.age += (int) interface.transmit_delay
            lsa.header.num_retrans := lsa.header.num_retrans + 1
            add lsa to the packet's "LSA_list"
            write statistic "LSA Retransmission Rate" (1 then 0)
    if a packet was opened: send it to the neighbour with retransmission NOT armed
    lsa_index := ctr + 1
lsa_rxmt_timer := schedule_call(next_rxmt_time, ospf_neighbor_lsa_rxmt)
```

Details with observable consequences:

- An LSA is retransmitted only when it has been on the list for **strictly more than**
  `retransmit_interval`; `lsa.timestamp` is set when the LSA is put on the list.
- Each retransmitted LSA has its age **incremented by `transmit_delay`, truncated to an integer
  second** (default 1 s), unless it is already at MaxAge.
- The retransmitted LS Update is sent with `rxmt_message = false`, so it does **not** arm the
  per-message retransmission timer — only the periodic `lsa_rxmt_timer` drives it.
- The MTU fit test compares the already-built packet's size against `mtu*8 - size(next LSA)`, so one
  LSA may overshoot the MTU by up to the size of one LSA. That is OPNET's behaviour and the packet
  is still sent.
- `num_retrans` is a per-LSA-header counter that our port needs as an observable field.

### 6.12 `ospf_neighbor_adj_tear`

**VERIFIED** `[nbr.c]`: clear `ls_transmit_list`; destroy and clear every header on
`dbase_sum_list`; clear `ls_request_list`; cancel `rxmt_timer`. It does **not** cancel
`lsa_rxmt_timer` and does not touch the inactivity timer.

### 6.13 `Down` enter executive (neighbour teardown)

**VERIFIED** `[nbr.c]` state 0 enter executive, read in full. Executed only when the event is one
of `Kill_Nbr`, `Inactive_Timer`, `Ll_Down`:

```
nbr_state := Down
master_status := false
dr_id := 0.0.0.0 ; backup_dr_id := 0.0.0.0
clear ls_transmit_list
destroy and clear dbase_sum_list
clear ls_request_list
(MANET only) destroy and clear the per-neighbour ack list
if event != Inactive_Timer: cancel inactive_timer
cancel rxmt_timer ; cancel lsa_rxmt_timer
destroy the stored last_message copy, set it to nil
```

The neighbour **process is not destroyed** — it stays in `Down` and can be revived by a Hello
(`Down → Init`) or by `Start` (`Down → Attempt`). **VERIFIED** `[nbr.c]`, `[nbr.ex]`
(`ospf_neighbor_create` is called only for genuinely new neighbours).

### 6.14 Packet transmission to a neighbour

`ospf_neighbor_message_send(nbr, pk, rxmt_message)`. **VERIFIED** `[nbr.ex]` lines 442–745, read in
full.

- The ICI handed to IP is named **`inet_encap_req`** and is a *static, reused* ICI. Attributes set:
  `dest_addr` (pointer to an `InetT_Address`), `src_addr` (NIL for v2 — IP picks the source),
  `out_intf_index`, `multicast_major_port` (unnumbered/multicast case only),
  `vrf_index` = `IPC_VRF_INDEX_NONE`, and `connection_class` = **1**.
  After the send, `out_intf_index` is reset to `IPC_INTF_INDEX_INVALID` and `vrf_index` back to
  none, because the ICI is reused. **VERIFIED** `[nbr.ex]`.
  (This refines §1's remark: OSPF has no ICI format of its own, but it *does* use IP's
  `inet_encap_req`.)
- Destination: the **neighbour's IP address** (unicast) normally; on an **unnumbered** interface
  the packet goes to `224.0.0.5` with `multicast_major_port` set to the interface index.
- `rxmt_message = true` arms `rxmt_timer` and stores `op_pk_copy(pk)` in `last_message_ptr`,
  destroying any previous copy. Used for DD and LS-Request packets (§6.5, §6.7).
- Statistics are written **only when `op_sim_time() > 0.0`** (§14), and always as a pair
  (value, then 0.0) so that the result is a rate.
- The packet leaves on `parent_router.ip_outstrm` with `op_pk_send_forced` (zero-delay forced send).
- If simulation efficiency has cut in, the packet is **destroyed instead of sent**.

### 6.15 Neighbour state initialised at bootstrap

**VERIFIED** `[nbr.c]` `ospf_neighbor_sv_init`: `nbr_state = Down`, `master_status = false`,
`sequence_num = (int) Uniform(0, 1000000)`, `dr_id = backup_dr_id = 0.0.0.0`,
`nbr_id = 0.0.0.0`, `options = 0` (no TOS routing, no AS-external capability advertised by default),
`priority` from the invoke-info, `ip_address` from the invoke-info,
`last_dd_lsa_header_index = 0`, and four empty lists: `ls_transmit_list`, `dbase_sum_list`,
`ls_request_list`, `pending_req`.

### 6.16 Common header check (`ospf_rcvd_pkt_header_check`)

Run first by **every** one of the five receive handlers, on the packet's `fields` structure cast to
`OspfT_Pkt_Header_Fields` (`router_id`, `area_id`, `ospf_version`, `instance_id` — the first four
members of every per-packet structure, which is why the header comment in `[pkt.h]` insists they
stay in that order). Returns the receiving `OspfT_Interface*`, or nothing.
**VERIFIED** `[proc.c]` lines 4038–4160, read in full.

```
intf := ospf_router_interface_find(receiving interface address)
if intf == nil:
    write the header-mismatch log (receiving address, sender router id); return nil
if intf.ospf_version != packet.ospf_version:
    return nil                                        # silently, no log
area := area_lookup(this process's area list, packet.area_id)
if area == intf.parent_area:    return intf           # ordinary intra-area packet
if area == the backbone area:                          # maybe a virtual link
    if this process has fewer than 2 areas:
        write the header-mismatch log; return nil
    vl := the virtual link whose transit area is intf.parent_area and whose
          neighbour router id is packet.router_id
    if vl == nil:   write the header-mismatch log; return nil
    return vl.virtual_ospf_intf_ptr
write the header-mismatch log; return nil              # area is neither the interface's nor 0
```

Every failure path except the version mismatch writes the header-mismatch log; the version
mismatch is the only silent drop. **VERIFIED** `[proc.c]`.

There is **no** OSPF version-number-in-packet check beyond the interface/packet match, no
authentication check (§11.1), no checksum check and no destination-address check.

### 6.17 Hello reception (`ospf_hello_message_rcvd`)

**VERIFIED** `[proc.c]` lines 1409–1930, read in full. In our own words:

```
fields := packet's "fields" structure
intf   := header_check(fields, receiving address)
# --- LLS / MANET gate ---
if fields.options has LLS:
    if the dynamic field at index 3 is absent: warn (the L bit is set but the HSN TLV is missing); drop
    if intf != nil and intf is not MANET:     warn name `hello_lls` (L bit on a non-MANET interface); drop
else:
    if intf != nil and intf is MANET:         warn name `hello_lls` (no L bit on a MANET interface); drop
if intf == nil: warn name `hello_inconsistent_header`; drop

# --- consistency checks, each dropping the packet with its own warning (§15.4) ---
if the interface is numbered and v2 and its type is neither Pt_To_Pt nor Virtual_Link:
    if fields.network_mask != intf.interface_mask:                                  drop
    if (receiving address & intf mask) != (source address & packet mask):           drop
if fields.hello_interval != intf.hello_interval:                                    drop
if fields.dead_interval  != intf.router_dead_interval:                              drop
if  fields.options has E  and intf.parent_area.area_type != Normal:                 drop
if !(fields.options has E) and intf.parent_area.area_type == Normal:                drop

# --- find or create the neighbour ---
if intf is Pt_To_Pt or Virtual_Link or (version is v3):
    nbr := find neighbour by ROUTER ID (fields.router_id)
else:
    nbr := find neighbour by SOURCE IP ADDRESS
    if nbr: nbr.router_id := fields.router_id
if intf is MANET: run the MANET hello processing and return
if nbr == nil:
    nbr := create a neighbour at the source address, priority = fields.router_priority,
           created with event Hello_Rcvd, and insert it into intf's neighbour list in
           ASCENDING neighbour-router-id order (`ospf_interface_neighbor_add` is the only way in
           and it uses `op_prg_list_insert_sorted`; **VERIFIED** `[intf.ex]` 1119-1145). The
           order is observable: a Hello emits its neighbour ids in list order, flooding, the
           LoadDone test and the NBMA successive-unicast loop all walk the list
invoke nbr with Hello_Rcvd                       # Down->Init, Attempt->Init, or no arc at all

# --- two-way test ---
if this router's router id appears in the packet's neighbour-ID field list:
    invoke nbr with Two_Way_Rcvd ; two_way := true
else:
    invoke nbr with One_Way_Rcvd ; drop the packet and RETURN

# --- priority ---
if nbr.priority != fields.router_priority:
    nbr.priority := fields.router_priority ; neighbour_change := true

# --- DR / BDR, translated from interface addresses to router IDs (v2) ---
msg_dr  := fields.designated_router         # an INTERFACE ADDRESS in v2
msg_bdr := fields.backup_designated_router
if v2:
    if a neighbour on this interface has interface address msg_dr:  msg_dr  := its router id
    if a neighbour on this interface has interface address msg_bdr: msg_bdr := its router id

if nbr.router_id == msg_dr and msg_bdr == 0.0.0.0 and intf state == Waiting:
    backup_seen := true
else if (nbr.router_id == msg_dr) != (nbr.dr_id == nbr.router_id):
    neighbour_change := true                 # the neighbour started or stopped claiming to be DR
if nbr.dr_id != msg_dr: nbr.dr_id := msg_dr

if nbr.router_id == msg_bdr and intf state == Waiting:
    backup_seen := true
else if (nbr.router_id == msg_bdr) != (nbr.backup_dr_id == nbr.router_id):
    neighbour_change := true
if nbr.backup_dr_id != msg_bdr: nbr.backup_dr_id := msg_bdr

if backup_seen:          invoke intf with Bkup_Seen
else if neighbour_change: invoke intf with Nbr_Change
drop the packet
```

Facts worth highlighting:

- **The one-way case returns early**, so a Hello that does not list us never updates the
  neighbour's priority or its idea of the DR/BDR. **VERIFIED** `[proc.c]`.
- **`Bkup_Seen` wins over `Nbr_Change`**: at most one interface event is generated per Hello, and
  the `Bkup_Seen` branch is taken whenever the interface is still in `Waiting`.
- In v2 the DR and BDR travel as **interface addresses** and are mapped back to router IDs by
  searching the interface's neighbour list; a DR that is not (yet) a known neighbour therefore
  stays an address and will not compare equal to any router ID. **VERIFIED** `[proc.c]`.
- The inactivity timer is reset not here but in the neighbour FSM's state-exit executives
  (§6.1, §6.8), which is why `Hello_Rcvd` needs no transition in `Init` and above.

### 6.18 Database Description reception (`ospf_dbase_desc_message_rcvd`)

**VERIFIED** `[proc.c]` lines 2647–3470, read in full. This is the master/slave negotiation and the
DD exchange proper.

```
fields := packet's "fields"; intf := header_check(...)
if intf == nil: warn; drop
mtu_bits := intf.mtu * 8
nbr := find neighbour (by router id for Pt_To_Pt / Virtual_Link / v3, else by source address)
if nbr == nil: warn "Unable to find neighbour for Database Description received on interface <a>"; drop
if nbr.state < Init: drop
if nbr.state == Init:
    invoke nbr with Two_Way_Rcvd ; re-read nbr.state
(MANET only: read the MDR TLV and possibly invoke Adj_OK)
if nbr.state == Two_Way: drop silently            # not an error

# ---------- ExStart: negotiate ----------
if nbr.state == Ex_Start:
    if  (I and M and MS all set) and int(packet.router_id) > int(our router id):
        nbr.master_status := false                       # WE are the slave
        nbr.sequence_num  := packet.sequence_number      # adopt the master's number
        nbr.options       := packet.options
        cancel nbr.rxmt_timer ; destroy nbr.last_message
        nbr.last_dd_lsa_header_index := 0
        invoke nbr with Neg_Done
    elif (I clear and MS clear) and packet.sequence_number == nbr.sequence_num
         and int(packet.router_id) < int(our router id):
        nbr.master_status := true                        # WE are the master
        nbr.options       := packet.options
        cancel nbr.rxmt_timer ; destroy nbr.last_message
        nbr.last_dd_lsa_header_index := 0
        invoke nbr with Neg_Done
    else:
        drop silently                                    # neither pattern matched

# ---------- Exchange: validate ----------
if nbr.state == Exchange:
    if I bit set:                     invoke Seq_Num_Mismatch ; drop
    if packet.options != nbr.options: invoke Seq_Num_Mismatch ; drop
    if we are master:
        if packet.seq == nbr.seq:        accept
        elif packet.seq == nbr.seq - 1:  drop silently            # duplicate
        else:                            accept := false
    else:                                                          # we are slave
        if packet.seq == nbr.seq + 1:    accept
        elif packet.seq == nbr.seq:                                # duplicate
            repeat our last DD: M bit set unless the summary list is exhausted
            (headers 0 .. last_dd_lsa_header_index-1, field size = index*160); drop
        else:                            accept := false
    if not accept: invoke Seq_Num_Mismatch ; drop
    # accepted: this is the implied ack of our last DD
    remove and destroy the first `last_dd_lsa_header_index` headers from dbase_sum_list
    if we are master: cancel rxmt_timer and destroy last_message

# ---------- Loading / Full: only duplicates are tolerated ----------
if nbr.state in {Loading, Full}:
    if packet.options != nbr.options or I bit set: invoke Seq_Num_Mismatch ; drop
    if we are master and packet.seq == nbr.seq - 1: drop silently
    if we are slave  and packet.seq == nbr.seq:
        if dbase_sum_list is empty: invoke Seq_Num_Mismatch ; drop      # past the hold window
        else: resend the whole remembered DD (all headers on the list); drop
    invoke Seq_Num_Mismatch ; drop                                      # anything else

# ---------- process the carried LSA headers ----------
for each header in the packet's LSA_header_list (removed from the head, in order):
    if v2 and type outside 1..5: FATAL (a Database Description listed an unknown LSA type)
    db := lookup(area, intf, header.link_state_id, header.router_id, header.type)
    if db == nil or compare(header, db.header) == +1:                   # we need this LSA
        remove and destroy the first matching header (same link_state_id, router_id, type)
            from our dbase_sum_list, if present
        append the header to nbr's LS-REQUEST list
    elif compare(header, db.header) == 0:                               # it already has it
        remove and destroy the first matching header from our dbase_sum_list, if present
        destroy the header
    else:                                                               # OUR copy is newer
        destroy the header
        # NOTE: our dbase_sum_list is deliberately NOT touched here, because the newer
        # instance still has to be offered to the neighbour

# ---------- reply ----------
if we are master:
    nbr.sequence_num := nbr.sequence_num + 1
    nbr.last_dd_lsa_header_index := 0
    if dbase_sum_list is empty and the packet's M bit is clear:
        invoke nbr with Exchg_Done
    elif dbase_sum_list is empty:
        send an empty DD (flags 0) with retransmission ARMED
    else:
        if mtu_bits > dd_header_size(256) + 160*|dbase_sum_list|:
            flags := 0 ; index := |dbase_sum_list|                      # everything fits
        else:
            flags := MORE ; index := (mtu_bits - 256) / 160
        send a DD carrying headers 0..index-1, field size index*160, retransmission ARMED
else:                                                                    # we are slave
    nbr.sequence_num := packet.sequence_number
    nbr.last_dd_lsa_header_index := 0
    packets_to_send := |dbase_sum_list| * 160 / (mtu_bits - 256) + 1
    if packets_to_send == 1 or dbase_sum_list is empty:
        flags := 0 ; index := |dbase_sum_list| (when packets_to_send == 1)
        send that DD with retransmission NOT armed
        if the packet's M bit is clear:
            schedule ospf_neighbor_dbase_sum_free at now + RouterDeadInterval
            invoke nbr with Exchg_Done
    else:
        flags := MORE ; index := (mtu_bits - 256) / 160
        send that DD with retransmission NOT armed
drop the packet
```

Rules that differ from a naive reading of RFC 2328 §10.6/§10.8 and must be copied:

- **The master always arms the retransmission timer; the slave never does.** The slave instead
  keeps its database-summary list for `RouterDeadInterval` after `Exchg_Done`
  (`ospf_neighbor_dbase_sum_free`) and replays it from there. **VERIFIED** `[proc.c]`.
- **The implied acknowledgement removes exactly `last_dd_lsa_header_index` headers** from the head
  of the summary list, not one.
- **Both halves of the negotiation check the router-ID ordering**, as a 32-bit integer comparison,
  and the slave branch additionally requires all three of I, M and MS; the master branch requires I
  and MS **clear** and the sequence number to match.
- `last_dd_lsa_header_index` is reset to 0 at `Neg_Done` and at the top of every reply, and is the
  only state that lets the slave replay the right prefix of its list.
- A DD header whose LSA we already have at **the same** instance removes the corresponding header
  from our own summary list — the "don't offer it what it just offered us" optimisation, which is
  not in the RFC. A header for which **our** copy is newer does **not** remove anything, because
  the newer instance still has to be offered. Getting these two branches the same way round is the
  difference between a correct and a truncated DD exchange.
- `num_dbase_sum` is sampled **before** the carried headers are processed and is not re-sampled
  afterwards, while the reply's fitting arithmetic uses a fresh `|dbase_sum_list|`. So when the
  carried headers empty the summary list, the master takes the "still have summaries" branch with a
  list size of 0 and sends an **empty DD with the M bit clear and retransmission armed** instead of
  raising `Exchg_Done`; the exchange then finishes one round trip later. This is OPNET's behaviour
  and our port must copy the stale read, not fix it. **VERIFIED** `[proc.c]` (the assignment to
  `num_dbase_sum` sits between the `Exchange` block and the `Loading`/`Full` block).

### 6.19 LS Request reception (`ospf_link_state_request_message_rcvd`)

**VERIFIED** `[proc.c]` lines 3512–3710, read in full.

```
fields := packet's "fields"; intf := header_check(...)
if intf == nil: warn; drop
nbr := find neighbour (router id for Pt_To_Pt / Virtual_Link / v3, else source address)
if nbr.state < Exchange: drop silently
reply_list := empty
while the packet's LSA_header_list is non-empty:
    h   := remove the head
    lsa := lookup(area, intf, h.link_state_id, h.router_id, h.type)
    destroy h
    if lsa == nil:
        invoke nbr with Bad_Ls_Req ; drop the packet and RETURN      # the rest is abandoned
    insert lsa at the HEAD of reply_list                              # NOTE: reverses the order
while reply_list is non-empty:
    open an LS Update for nbr
    for each lsa taken from the head:
        add it to the packet
        if the next lsa would make size(pk) > mtu_bits - size(next lsa): break
    send the LS Update with retransmission NOT armed
drop the packet
```

Two details: the requested LSAs are collected by inserting at the **head**, so the LS Updates carry
them in **reverse request order**; and one LS Request can produce **several** LS Updates, each sent
immediately and none of them armed for retransmission (the periodic `lsa_rxmt_timer` is not involved
either, because these LSAs are not put on the retransmission list by this path).

### 6.20 LS Update reception (`ospf_link_state_update_message_rcvd`)

**VERIFIED** `[proc.c]` lines 3716–3822.

```
intf := header_check(...)
if intf == nil: warn; drop
nbr := find neighbour as usual
if nbr == nil
   or (intf is not MANET and nbr.state < Exchange)
   or (intf is MANET     and nbr.state < Two_Way):
    drop the packet
else:
    ospf_lsa_list_process(the packet's LSA_list, area, nbr, is_dest_multicast)   # §8.12
    drop the packet
```

`is_dest_multicast` is handed down from the root process's dispatch and only matters for MANET.

### 6.21 LS Acknowledgement reception (`ospf_link_state_ack_message_rcvd`)

**VERIFIED** `[proc.c]` lines 3825–4035, read in full.

```
intf := header_check(...)
if intf == nil: warn; drop
nbr := find neighbour as usual
if nbr.state < Exchange: drop silently
(MANET only: headers for LSAs we do not have, or have older, go on nbr's per-neighbour ack list,
 at most one instance per (type, link state id, router id), the older instance being destroyed)
for each header in the packet's LSA_header_list (removed from the head, in order):
    lsa := lookup on nbr's LS-RETRANSMISSION list by (link state id, router id, type)
    if lsa != nil and compare(header, lsa.header) == 0:
        remove it from the retransmission list (ospf_neighbor_lsa_rxmt_remove)
        trace "LSA (<seq>) originated by router <id>, is acknowledged by neighbor <id>"
    destroy the header
drop the packet
```

An acknowledgement for an instance that is **not identical** (compare ≠ 0) is silently ignored, and
there is no "unexpected acknowledgement" warning.


### 6.22 Event dispatch: `OspfI_Neighbor_Trans_Table`

`ospf_neighbor_invoke(neighbour, event)` indexes an 8x13 table of handler functions by
`(nbr_state, event)` and calls the cell's handler; it never touches the FSM itself.
**VERIFIED** `[nbr.ex]` lines 77–215 (`OspfI_Neighbor_Trans_Table`) and 1189–1215
(`ospf_neighbor_invoke`), read in full.

Handler kinds **VERIFIED** `[nbr.ex]` lines 1274–1400:

| handler | what it does |
|---|---|
| `ospf_neighbor_process_invoke` | `op_pro_invoke` with the event in argument memory (the parent-invocation path of §1.1). As on the interface it fills in **only** `neighbor_event`; the other three members of the `OspfT_Neighbor_Invoke_Info` it passes are uninitialised stack memory |
| `ospf_neighbor_inactive_reset` | cancel the pending inactivity timer and re-arm it at `now + RouterDeadInterval`, subject to the simulation-efficiency guard (§6.8). The FSM is **not** entered |
| `ospf_neighbor_adj_reform` | call `ospf_neighbor_adj_eval` (§6.3) and `process_invoke` **only if it returns false** |
| `ospf_neighbor_event_suppress` | nothing at all |
| `ospf_neighbor_undef_handler` | writes the warning `Invalid state/event combination: Event <e> received in state <s> in neighbor <id>` through `ospf_warn_error` and returns; it does **not** end the simulation |

With `inv` = `process_invoke`, `rst` = `inactive_reset`, `ref` = `adj_reform`,
`sup` = `event_suppress`, `und` = `undef_handler`. **VERIFIED** `[nbr.ex]`:

| state \ event | `Hello_Rcvd` | `Start` | `Two_Way_Rcvd` | `Neg_Done` | `Exchg_Done` | `Bad_Ls_Req` | `Load_Done` | `Adj_OK` | `Seq_Num_Mismatch` | `One_Way_Rcvd` | `Kill_Nbr` | `Inactive_Timer` | `Ll_Down` |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| `Down` | **inv** | **inv** | und | und | und | und | und | und | und | und | sup | sup | sup |
| `Attempt` | **inv** | und | und | und | und | und | und | und | und | und | **inv** | **inv** | **inv** |
| `Init` | **rst** | sup | **inv** | und | und | und | und | und | und | sup | **inv** | **inv** | **inv** |
| `Two_Way` | **rst** | sup | sup | und | und | und | und | **inv** | und | **inv** | **inv** | **inv** | **inv** |
| `Ex_Start` | **rst** | sup | sup | **inv** | und | und | und | **ref** | und | **inv** | **inv** | **inv** | **inv** |
| `Exchange` | **rst** | sup | sup | und | **inv** | **inv** | und | **ref** | **inv** | **inv** | **inv** | **inv** | **inv** |
| `Loading` | **rst** | sup | sup | und | und | **inv** | **inv** | **ref** | **inv** | **inv** | **inv** | **inv** | **inv** |
| `Full` | **rst** | sup | sup | und | und | **inv** | und | **ref** | **inv** | **inv** | **inv** | **inv** | **inv** |

Consequences beyond §6.4:

- **A Hello never enters the neighbour FSM above `Attempt`.** It only resets the inactivity timer.
  So no state-exit executive runs, no `current_event` is refreshed, and nothing in §6.10 fires.
- **`Adj_OK` only enters the FSM when the adjacency must be torn down** (§6.2, §6.4).
- **`Kill_Nbr`, `Inactive_Timer` and `Ll_Down` in `Down` are suppressed**, which is the mechanism
  behind "`Down` has no self-arc" — a second teardown is a no-op rather than an error. In
  `Attempt` and above all three enter the FSM.
- **`Start` above `Down` is suppressed**, so the DR election's step-6 `Start` fan-out (§5.9) only
  has an effect on neighbours still in `Down`.
- **`Two_Way_Rcvd` in `Two_Way` and above is suppressed**, so a repeated two-way Hello cannot
  re-enter `DetAdj`; only `Adj_OK` can.
- **`One_Way_Rcvd` in `Init` is suppressed**, so a Hello that stops listing us while the neighbour
  is only in `Init` changes nothing.
- Every `und` cell is reachable only from a model bug and costs one Protocol-log warning, not a
  simulation abort. An implementation that aborts instead will fail runs OPNET completes.

The trace line emitted before dispatch, under tag `ospf_event`, is
`On neighbor <id> in state <state>, invoked event <event>`. **VERIFIED** `[nbr.ex]`.

---

## 7. Packet formats

All five OSPFv2 packets are OPNET packet formats of 3–5 fields. The real protocol header is not
modelled field by field: a fixed-size **`header info`** field stands in for the on-the-wire bytes,
and the data OPNET actually reads is carried in a **structure field** named `fields`, whose declared
*size in bits* is what accounts for the modelled bytes. Our port must copy both the sizes and the
structure contents.

Every `.pk.m` below was decoded from the binary with a length-prefixed-string tokeniser plus `xxd`.
**VERIFIED** `[pk]`.

### 7.1 Common header accounting

**VERIFIED** `[pk]`, and `[msg.ex]` (`ospf_message_dd_header_size`, `ospf_message_lsr_header_size`,
`ospf_message_lsack_header_size`, `ospf_message_lsa_header_size`).

| quantity | OSPFv2 | OSPFv3 |
|---|---|---|
| `type` field | 8 bits | 8 bits |
| `header info` field | 184 bits | 120 bits (set at runtime) |
| `type` + `header info` | **192 bits = 24 bytes** (the RFC 2328 OSPF header) | 128 bits = 16 bytes |
| DD header total (`ospf_message_dd_header_size`) | **256** bits | 224 bits |
| LS-Request header total (`ospf_message_lsr_header_size`) | **192** bits | 128 bits |
| LS-Ack header total (`ospf_message_lsack_header_size`) | **184** bits | 120 bits |
| one LSA header (`ospf_message_lsa_header_size`) | **160** bits = 20 bytes | 160 bits |

Note the inconsistency that is nevertheless what the model does: the LS-Ack "header size" used for
MTU arithmetic is 184 bits (it omits the 8-bit `type`), while the LS-Request one is 192 bits
(it includes it), and the DD one is 256 bits (192 header + 64 `fields`). **VERIFIED** `[msg.ex]`.

### 7.2 Hello (`ospf_hello_v2`, type = 1)

Fields, in order. **VERIFIED** `[pk]`, `[msg.ex]` `ospf_message_hello_create`.

| idx | field name | kind | size (bits) | default | notes |
|---|---|---|---|---|---|
| 0 | `type` | integer, signed big-endian | 8 | 1 | `OSPFC_PKT_FIELD_TYPE` |
| 1 | `fields` | structure | **160** | unset | `OspfT_Hello_Pkt_Fields`, §7.2.1 |
| 2 | `header info` | information | **184** | set | padding for the OSPF header |
| 3+i | (dynamic) | integer | **32** each | — | one neighbour router ID per listed neighbour |

`OSPFC_HELLO_NUM_STATIC_FIELDS = 3` is the index of the first dynamic neighbour field.
Base packet = 8 + 160 + 184 = **352 bits (44 bytes)**, plus 32 bits per listed neighbour.
160 bits is exactly the 20-byte RFC 2328 Hello body (mask, HelloInterval, Options, Rtr Pri,
RouterDeadInterval, DR, BDR). **VERIFIED** `[pk]`.

#### 7.2.1 `OspfT_Hello_Pkt_Fields` (`[pkt.h]`, **VERIFIED**)

| member | type | filled with |
|---|---|---|
| `router_id` | router ID | this router's router ID |
| `area_id` | area ID | the interface's `area_id` |
| `ospf_version` | enum | 2 or 3 |
| `instance_id` | uint8 | v3 only; 0 for v2 |
| `v2_v3.network_mask` | IPv4 address | v2: the interface's subnet mask (`v2_v3.intf_id` instead for v3) |
| `hello_interval` | double | the interface's `hello_interval` |
| `router_priority` | int | the interface's `router_priority` |
| `dead_interval` | double | the interface's `router_dead_interval` |
| `designated_router` | address | **v2: the DR's *interface address* (`dr_intf_addr`)**; v3: the DR's router ID |
| `backup_designated_router` | address | **v2: the BDR's *interface address*** ; v3: router ID |
| `options` | int | `OSPFC_MSG_EXT_SET` (1<<1, the E bit) iff the area type is `Normal`; otherwise 0. MANET additionally sets `OSPFC_MSG_LLS_SET` and possibly `OSPFC_MSG_DIFF_SET` |

Neighbour list rule: a neighbour is listed **iff its state is `Init` or higher**, and the list is
built by walking the interface's neighbour list in order. **VERIFIED** `[msg.ex]`.

There is **no authentication type or authentication data field anywhere in the model** — see §11.

### 7.3 Database Description (`ospf_dbase_desc_v2`, type = 2)

**VERIFIED** `[pk]`, `[msg.ex]` `ospf_message_dbase_desc_create`.

| idx | field name | kind | size (bits) | default | notes |
|---|---|---|---|---|---|
| 0 | `type` | integer | 8 | 2 | |
| 1 | `fields` | structure | **64** (v2) / 96 (v3, set at runtime) | unset | models Interface MTU + Options + DD Sequence Number |
| 2 | `header info` | information | **184** (v2) / 120 (v3) | set | |
| 3 | `MDR_TLV` | structure | **96** | unset | MANET only; attached only when the neighbour is in `ExStart` |
| 4 | `LSA_header_list` | structure | 32 declared, **set to 0 at create** | unset | grown by 160 bits per appended LSA header |

`OspfT_Dbase_Desc_Pkt_Fields` (**VERIFIED** `[pkt.h]`): `router_id`, `area_id`, `ospf_version`,
`instance_id`, `options`, `IMS_bits`, `sequence_number`.

- `options` = E bit iff the area is `Normal`, else 0 (plus the LLS bit for MANET).
- `IMS_bits` = the caller's flags, **OR** `OSPFC_MSG_DBASE_DESC_MASTER_SET` (1) when
  `neighbour.master_status` is true. So the master bit in the packet always reflects
  `master_status` at send time, independent of the caller's flags.
- `sequence_number` = `neighbour.sequence_num`.
- The declared interface MTU is **not actually carried as data** — only its 64 bits of size are
  accounted for. OPNET therefore never performs the RFC 2328 MTU-mismatch check. **VERIFIED**
  `[msg.ex]`, `[pkt.h]` (no MTU member in the structure).

### 7.4 LS Request (`ospf_ls_request_v2`, type = 3)

**VERIFIED** `[pk]`, `[msg.ex]`.

| idx | field name | kind | size (bits) | notes |
|---|---|---|---|---|
| 0 | `type` | integer | 8 | default 3 |
| 1 | `fields` | structure | **0** | the format's own comment says this field carries modelling information and does not count toward the packet size |
| 2 | `header info` | information | **184** | |
| 3 | `LSA_header_list` | structure | 32 declared, **set to 0 at create**, then overwritten with `n * 96` | one 96-bit request entry per requested LSA (§6.7) |

`OspfT_Ls_Request_Pkt_Fields`: `router_id`, `area_id`, `ospf_version`, `instance_id`.
**VERIFIED** `[pkt.h]`.

### 7.5 LS Update (`ospf_ls_update_v2`, type = 4)

**VERIFIED** `[pk]`, `[msg.ex]`.

| idx | field name | kind | size (bits) | notes |
|---|---|---|---|---|
| 0 | `type` | integer | 8 | default 4 |
| 1 | `fields` | structure | **32** | the RFC's "# advertisements" word |
| 2 | `header info` | information | **184** | |
| 3 | `LSA_list` | structure | 32 declared, **set to 0 at create**, then grown per LSA | the actual LSAs |

`OspfT_Ls_Update_Pkt_Fields`: `router_id`, `area_id`, `ospf_version`, `instance_id`,
`num_advertisements`. `num_advertisements` is incremented by `ospf_message_lsa_add`.
**VERIFIED** `[pkt.h]`, `[msg.ex]`.

Per-LSA size added to `LSA_list` (**VERIFIED** `[msg.ex]` `ospf_message_lsa_add` and
`ospf_message_lsa_size`), in **bytes** before the ×8:

| LSA type | modelled body size | + header |
|---|---|---|
| 1 Router-LSA | `4 + 12 * num_links` | +20 |
| 2 Network-LSA | `4 + 4 * num_attached_routers` | +20 |
| 3 Network-Summary | **fixed 8** | +20 |
| 4 ASBR-Summary | **fixed 8** | +20 |
| 5 AS-External | **fixed 16** | +20 |

So a Router-LSA with *n* links costs `(24 + 12n)` bytes, a Network-LSA with *r* routers
`(24 + 4r)` bytes, a summary LSA 28 bytes and an AS-external LSA 36 bytes. Adding an LSA of any
other type raises a warning and adds nothing. **VERIFIED** `[msg.ex]`.

### 7.6 LS Acknowledgement (`ospf_ls_ack_v2`, type = 5)

**VERIFIED** `[pk]`, `[msg.ex]`.

| idx | field name | kind | size (bits) | notes |
|---|---|---|---|---|
| 0 | `type` | integer | 8 | default 5 |
| 1 | `fields` | structure | **0** | modelling information only |
| 2 | `header info` | information | **184** | |
| 3 | `LSA_header_list` | structure | 32 declared, **set to 0 at create**, then `n * 160` | one 20-byte LSA header per ack |

`OspfT_Ls_Ack_Pkt_Fields`: `router_id`, `area_id`, `ospf_version`, `instance_id`.
A *direct* ack always carries exactly one header and sets the field size to 160 bits.
**VERIFIED** `[lsa.ex]` `ospf_lsa_ack_direct_send`.

### 7.7 ICIs

OSPF defines **no ICI format of its own** (§1). Outbound it installs IP's `inet_encap_req` ICI; the
attributes it sets are listed in §6.14. Inbound, the root process reads the source address and the
ICI IP attached to the packet (state variables `ospf_message_src_addr`, `ospf_message_ici_ptr`).
**VERIFIED** `[nbr.ex] [intf.ex] [v2.c]`.

---

## 8. LSAs: types, fields, ageing, flooding, installation

### 8.1 Which LSA types exist in OSPFv2

**VERIFIED** `[lsa.h]`, and `[lsa.ex]` `ospf_lsa_list_process` (which rejects any v2 LSA whose type
is `< 1` or `> 5`), and `[lsa.ex]` `ospf_lsa_create` (which has cases only for types 1–5 and
fatal-errors otherwise).

| type | name | scope | originated by |
|---|---|---|---|
| 1 | Router-LSA (`Router_Links`) | area | every router, one per area it is in |
| 2 | Network-LSA (`Network_Links`) | area | the DR of a transit network |
| 3 | Network-Summary-LSA (`Network_Summary_Links`) | area | ABRs |
| 4 | ASBR-Summary-LSA (`ASBR_Summary_Links`) | area | ABRs |
| 5 | AS-External-LSA (`AS_External_Links`) | AS (router-wide list) | ASBRs |

Types 6–10 of the enumeration are OSPFv3 only. **There is no type 7 NSSA-external LSA** — the
value 7 is reused for the v3 Inter-Area-Router LSA, so NSSA and type-7-to-type-5 translation are
not modelled at all (§10.3, §16). **VERIFIED** `[lsa.h] [defs.h]`.

### 8.2 LSA header (`OspfT_Lsa_Header`) — 160 bits modelled

**VERIFIED** `[lsa.h]`. The *modelled* size is a flat 160 bits (20 bytes); the members below are
the data OPNET actually carries, and the field-index constants in §2.6 give the on-the-wire order.

| member | modelled width | RFC 2328 counterpart | notes |
|---|---|---|---|
| `age` | 16 bits of the 160 | LS Age | `int`, seconds; see §8.4 |
| (Options) | 8 bits of the 160 | Options | **not represented as data at all** — the header struct has no options member, even though the field index `OSPFC_MSG_LSAH_FD_OPTIONS = 2` exists |
| `type` | 8 | LS Type | `OspfT_Lsa_Type` |
| `link_state_id` | 32 | Link State ID | IPv4 address |
| `router_id` | 32 | Advertising Router | |
| `sequence_num` | 32 | LS Sequence Number | `int`, see §8.3 |
| `checksum` | 16 | LS Checksum | **not computed**; see §8.5 |
| (length) | 16 | Length | not represented; the packet field sizes carry it |
| `num_retrans` | — | — | **OPNET-only** bookkeeping: how many times this LSA has been retransmitted |

`ospf_lsa_header_create(type, orig_router_id, link_state_id)` sets `age = 0`,
`num_retrans = 0`, `checksum = 0`, and takes the next sequence number. **VERIFIED** `[lsa.ex]`.

### 8.3 Sequence numbers — one global counter

```c
int OspfI_Lsa_Seq_Num = 0;                        /* file-scope global */
...
lsa_header_ptr->sequence_num = OspfI_Lsa_Seq_Num++;
```

**VERIFIED** `[lsa.ex]` lines 44 and 193; a grep over the whole library finds only these two
writes plus the adjustment in `ospf_lsa_self_orig_rcvd`.

This is a **single counter shared by every router, every area and every LSA type in the whole
simulation**, starting at 0. It is *not* per-LSA-instance and it is *not* RFC 2328's
`InitialSequenceNumber` (0x80000001). Consequences our port must reproduce:

- The first LSA ever created anywhere in the run has sequence number 0, the second 1, and so on;
  the number therefore encodes the global creation order of LSAs.
- Comparing two instances of the *same* LSA by sequence number still works, because a
  re-origination always gets a larger number than its predecessor.
- `ospf_lsa_self_orig_rcvd` raises the global counter when it receives a self-originated LSA with a
  sequence number above the counter (`OspfI_Lsa_Seq_Num = received + 1`), which only matters when
  an external/real router injects LSAs. **VERIFIED** `[lsa.ex]`.
- **This is a hazard for our parallel kernel**: a global mutable counter touched by every partition
  would destroy determinism. See §17 for how to keep it deterministic.

### 8.4 Ageing — OPNET does not age LSAs with time

**VERIFIED** by exhaustive grep: the only writes to `lsa_header.age` in the v2 code are

1. `age = 0` at header creation (`[lsa.ex]`);
2. `age += (int) interface.transmit_delay` when the LSA is put into an LS Update during
   **flooding** (`[area.ex]` `ospf_area_flood`) and during **retransmission** (`[nbr.ex]`
   `ospf_neighbor_lsa_rxmt`), in both cases only when `age != MaxAge`;
3. `age = OSPFC_MAX_AGE` in `ospf_lsa_flush` (`[lsa.ex]`);
4. `age` copied verbatim by `ospf_lsa_header_copy` (`[lsa.ex]`).

There is **no periodic ageing timer and no refresh**: `OSPFC_LS_REFRESH_TIME` (1800) is defined in
`[const.h]` and **never referenced anywhere in the library** (verified by
`grep -rn OSPFC_LS_REFRESH_TIME` over `~/opnet_std/std`, which matches only the `#define`).
So in OPNET 14.5:

- an LSA's age counts **hops × TransmitDelay**, not elapsed time;
- an LSA never reaches MaxAge by itself, so it is never self-expired;
- a router never re-originates an LSA every 30 minutes;
- `OSPFC_MAX_AGE` (3600) functions purely as a **flush marker**.

This is the single largest deliberate simplification in the model, and our implementation must copy
it exactly or every LSDB comparison against OPNET will drift. **VERIFIED**, see §16.

### 8.5 Checksum

`OspfT_Lsa_Header.checksum` is never computed. It is initialised to 0, copied along with the header,
and the header comment states plainly that the field exists only so that a checksum read out of an
arriving LS Update can be echoed back in the corresponding LS Ack. `ospf_lsa_compare` does **not**
look at it. **VERIFIED** `[lsa.h] [lsa.ex]`. Our port therefore stores and echoes a 16-bit value
and never validates it.

### 8.6 LSA freshness comparison (`ospf_lsa_compare`)

**VERIFIED** `[lsa.ex]` lines 951–992, read in full. Returns +1 if the first header is more recent,
−1 if the second is, 0 if they are to be treated as the same instance.

```
compare(a, b):
    if a.seq > b.seq: return +1
    if a.seq < b.seq: return -1
    if a.age == b.age: return 0
    if a.age == MaxAge: return +1
    if b.age == MaxAge: return -1
    if (a.age - b.age) > MaxAgeDiff(900): return -1        # a is much older
    if (b.age - a.age) > MaxAgeDiff(900): return +1
    return 0
```

Differences from RFC 2328 §13.1 to carry over: **no checksum comparison step**, and the sequence
number is a signed `int` compared with plain `>`/`<` (no 32-bit wrap handling).

### 8.7 Router-LSA (type 1) construction

`ospf_area_router_links_lsa_create(area, override_timer_check)`. **VERIFIED** `[area.ex]` lines
1420–1757, read in full.

Two early returns before anything is built: the function hands over to the v3 variant when
`area.ospf_version == OspfC_Version_3`, and it returns **nothing** when
`area.parent_router.ospf_active` is false — a node whose OSPF process has not started, or has been
stopped, originates no router-LSA at all. `ospf_interface_network_links_lsa_create` has the same
`ospf_active` gate. **VERIFIED** `[area.ex]` lines 1444–1452, `[intf.ex]` lines 1410–1413.

Header: `link_state_id` = `router_id` = **this router's router ID** (so there is exactly one
router-LSA per router per area).

`router_options` bits (**VERIFIED** `[area.ex]`):

| bit | set when |
|---|---|
| `OSPFC_LSA_ROUTER_VIRTUAL_ENDPOINT` (1<<2, V) | `ospf_virtual_link_endpoint_check(area)` is true |
| `OSPFC_LSA_ROUTER_ABR` (1<<0, B) | `ospf_area_border_router_check(router)` is true |
| `OSPFC_LSA_ROUTER_ASBR` (1<<1, E) | `ospf_area_as_border_router_check(router)` is true **and** the area type is neither `Stub` nor `Totally_Stub` |

MinLSInterval guard, run unless `override_timer_check`: if an instance is already installed and
`now - instance.timestamp < OSPFC_MIN_LS_INTERVAL` (5 s), then — if the instance is not already
marked — set `instance.replace = true`, schedule `ospf_area_router_links_lsa_regenerate` at
`instance.timestamp + 5 s`, and **return nothing**. **VERIFIED** `[area.ex]`.

Link entries, in the order they are appended:

1. **Loopback interfaces** (walked first): for each, the secondary addresses as stub links, then one
   `Stub_Net` link with `link_id` = the loopback address, `link_data` = its mask, cost =
   **1 by default, or 0 when the IP module's `vendor_name` is exactly `"Juniper Networks"`**.
   **VERIFIED** `[area.ex]` (the vendor string comparison is literal).
2. **Each physical interface of the area** in list order; interfaces whose operational state is
   `Down` are skipped. For a non-virtual-link interface, the secondary addresses are added as stub
   links at the interface cost first. Then, by interface state:

| interface state | link(s) added |
|---|---|
| `Pt_To_Pt`, no neighbours, not a virtual link, numbered | one `Stub_Net`: `link_id` = interface address masked, `link_data` = mask, cost = interface cost |
| `Pt_To_Pt`, virtual link | only if the single neighbour is `Full`: one `Virtual_Link`: `link_id` = neighbour router ID, `link_data` = this interface's IPv4 address, cost = interface cost |
| `Pt_To_Pt` / `Pt_To_Multi_Pt` with neighbours | one `Point_To_Point` per neighbour **in state `Full`**: `link_id` = neighbour router ID, `link_data` = **this** interface's IPv4 address, cost = interface cost. Then, if the interface is numbered, one extra `Stub_Net`: for `Pt_To_Multi_Pt` → `link_id` = own interface address, `link_data` = 255.255.255.255, **cost 0**; for `Pt_To_Pt` → `link_id` = masked interface address, `link_data` = mask, cost = interface cost |
| `Waiting` | one `Stub_Net`: masked interface address / mask / interface cost |
| `DR`, `Backup`, `DR_Other` | if at least one neighbour is `Full`: one `Transit_Net`: `link_id` = **the DR's interface address** (`dr_intf_addr`), `link_data` = own interface address, cost = interface cost. Otherwise the same `Stub_Net` as in `Waiting` |

**VERIFIED** `[area.ex]`.

`OspfT_Lsa_Router_Links_Info` (**VERIFIED** `[lsa.h]`): `link_id` (32 bits), `link_data` (32),
`link_type` (8 as `OSPFC_MSG_ROUTER_LINKS_FD_LINK_TYPE`), `link_cost` (16), and a pointer to
`OspfT_Lsa_Mpls_Info` which carries `link_bandwidth` (double), `link_delay` (double), `link_name`,
`supported_resource_class`, `iface_mpls_status`. The MPLS members are the field indices 6–9 of §2.6
and have **no RFC 2328 counterpart**; they are set only on `Point_To_Point` and `Transit_Net` links,
by `ospf_area_lsa_mpls_info_set`. They do not change the modelled 12 bytes per link.
**VERIFIED** `[lsa.h] [area.ex] [msg.ex]`.

There is **no "number of TOS" / per-TOS metric** anywhere: the header comments say TOS metrics are
not modelled, and the size formulas confirm it (12 bytes per link exactly). **VERIFIED**
`[msg.ex]`.

### 8.8 Network-LSA (type 2) construction

`ospf_interface_network_links_lsa_create(interface, override_timer_check)`.
**VERIFIED** `[intf.ex]` lines 1394–1512, read in full.

- Precondition: the interface's state must be **exactly `DR`** and at least one neighbour must be
  in `Full`; otherwise nothing is created.
- Header: `router_id` = this router's router ID; `link_state_id` = **v2: this interface's IPv4
  address** (v3: the interface index).
- Body `OspfT_Lsa_Network_Links`: `network_mask` (32 bits) = the interface's mask; `router_list` =
  the router IDs of every neighbour in `Full`, in neighbour-list order, **followed by this router's
  own router ID last**. **VERIFIED** `[intf.ex]`.
- Same MinLSInterval guard as the router-LSA, with its own event handle
  `network_lsa_regeneration_evhandle` and handler `ospf_interface_network_links_lsa_regenerate`.
- `ospf_interface_network_links_originate` installs the LSA, cancels a pending regeneration event,
  appends it to the caller's flood list, and leaves the flooding to the caller.

### 8.9 Summary-LSA (type 3) and ASBR-Summary-LSA (type 4) bodies

`OspfT_Lsa_Network_Summary_Links` and `OspfT_Lsa_ASBR_Summary_Links` are **the same struct**:
`network_mask` (32 bits) and `network_cost` (int). Modelled body size is a fixed **8 bytes**, i.e.
mask (4) + TOS/metric word (4). **VERIFIED** `[lsa.h] [msg.ex]`.

For a type-4 LSA the `link_state_id` is the ASBR's router ID and the mask field is unused
(it is present in the struct because the two types share it).

### 8.10 AS-External-LSA (type 5) body

`OspfT_Lsa_AS_External_Links` (**VERIFIED** `[lsa.h]`):

| member | modelled width | notes |
|---|---|---|
| `network_mask` | 32 bits | |
| `network_cost` | 24 bits of the metric word | |
| `type` | the E bit | `Type_1` = 1 (E1), `Type_2` = 2 (E2) |
| `forwarding_address` | 32 bits | |
| `area_id` | — | **OPNET-only**: which area the LSA was installed/received in. AS-external LSAs live on a router-wide list, so the area has to be recorded. The header comment states explicitly that this member does not contribute to the LS Update size |

Modelled body size: fixed **16 bytes** = mask 4 + TOS/metric 4 + forwarding address 4 + external
route tag 4. But **the external route tag is not modelled as data**: the field index
`OSPFC_MSG_AS_EXTERNAL_LINKS_FD_ROUTE_TAG = 6` exists in `[const.h]` and is referenced nowhere else
in the library (verified by grep over `~/opnet_std/std`), and the struct has no tag member. Only
TOS 0 is modelled. **VERIFIED** `[lsa.h] [const.h] [msg.ex]`.

### 8.11 LSA wrapper (`OspfT_Lsa`)

**VERIFIED** `[lsa.h]`:

| member | meaning |
|---|---|
| `timestamp` | simulation time at which this instance was installed; drives MinLSInterval and MinLSArrival |
| `lsa_header_ptr` | the header |
| `replace` | "this instance is slated for replacement" — set by the MinLSInterval guard; a flooding pass **skips** every LSA with `replace == true`, and `ospf_lsa_list_process` destroys arriving LSAs marked that way |
| `rxmt_count` | how many neighbour retransmission lists this LSA currently sits on; a MaxAge LSA is removed from the database only when this is 0 |
| `lsa_data` | union of the type-specific bodies |

### 8.12 Arrival rules — `ospf_lsa_list_process`

The receive-side LSA rules, run once per LSA in an arriving LS Update.
**VERIFIED** `[lsa.ex]` lines 1298–1600, read in full. Written in our own words:

```
for each lsa in the update's LSA_list (removed from the head, in order):
    if lsa.replace:                       destroy it; next
    if version is v2 and not (1 <= lsa.type <= 5):
        warn "Invalid LSA type found."; destroy it; next
    db := lookup(area, interface, lsa.link_state_id, lsa.router_id, lsa.type)

    # --- case A: MaxAge LSA for something we do not have ---
    if lsa.age == MaxAge and db == nil:
        send a DIRECT ack to the sending neighbour
        purge equal-or-older entries for this LSA from the neighbour's LS-request list
        if neighbour state is Exchange or Loading: install lsa into the database
        else:                                      destroy lsa
        next

    # --- case B: new or strictly more recent ---
    if db == nil or compare(lsa, db) == +1:
        if db != nil and (now - db.timestamp) < MinLSArrival(1 s):
            destroy lsa; next                      # arrived too soon: silently dropped, NO ack
        append lsa to the flood list
        if lsa.router_id == our router id:  self_orig_rcvd(lsa, interface)      # §8.13
        install lsa into the database                                           # AFTER the above
        next                                       # the ack, if any, comes out of the flood pass

    # --- case C: it is still on our LS-request list ---
    if lsa is found on the neighbour's LS-request list:
        invoke the neighbour with Bad_Ls_Req
        clear both LSA lists and RETURN (the remaining LSAs in this update are discarded)

    # --- case D: same instance as our database copy ---
    if compare(lsa, db) == 0:
        if the LSA is on this neighbour's LS-retransmission list:
            remove it (implied acknowledgement)
            if our interface state is Backup and the LSA came from the DR:
                send a DELAYED ack
        else:
            send a DIRECT ack                      # duplicate, not an implied ack
        destroy lsa; next

    # --- case E: our database copy is more recent ---
    if db.age < MaxAge and (now - db.timestamp) > MinLSArrival(1 s):
        unicast an LS Update carrying OUR copy back to that neighbour (retransmission not armed)
    else:
        warn "Received LSA (<seq>) on interface <addr> that is older than database instance."
    destroy lsa; next

flood(area, flood list, received-from neighbour, ...)
```

Note in case C that the whole remainder of the update is dropped, not just the offending LSA.
**VERIFIED** `[lsa.ex]`.

### 8.13 Receiving one's own LSA (`ospf_lsa_self_orig_rcvd`)

**VERIFIED** `[lsa.ex]` lines 1600–1670.

```
db := lookup(area, interface, lsa.link_state_id, lsa.router_id, lsa.type)
if db == nil:
    flush(lsa, area)                       # sets age := MaxAge and re-floods it
    if lsa.rxmt_count == 0 and lsa.age == MaxAge and no neighbour is in Exchange/Loading:
        remove it from the database
    return
if compare(lsa, db) == +1:
    if lsa.sequence_num > OspfI_Lsa_Seq_Num:  OspfI_Lsa_Seq_Num := lsa.sequence_num + 1
    switch lsa.type:
        Router_Links:   originate the area's router-LSA, flood it into the area
        Network_Links:  originate this interface's network-LSA, flood it into the area
        anything else:  warn name `self_orig_unknown_type` and do NOTHING
```

Only types 1 and 2 are re-originated. A self-originated **type 3, 4 or 5** LSA that comes back
newer than our copy produces a warning and no re-origination, so our port must not generalise this
to "re-originate whatever type it was". **VERIFIED** `[lsa.ex]` lines 1624–1664.

### 8.14 MaxAge flushing and purging

- `ospf_lsa_flush(lsa, area)`: set `age = MaxAge`, flood that one LSA into the area; trace tag
  `ospf_flush`, message "Flushing LSA (seq) out of area (id)". **VERIFIED** `[lsa.ex]`.
- `ospf_lsa_max_age_purge(router)`: walk **every area's** router-LSA list, network-LSA list and
  network-summary-LSA list and delete every LSA with `age == MaxAge && rxmt_count == 0`; then set
  the routing table's `dirty_flag` and, if SPF is LSA-driven (`spf_calc_delay != -1`), schedule an
  SPF run. It walks **exactly those three lists**: the ASBR-summary list, the router-wide
  AS-external lists and the v3 lists are **not** purged here, so a MaxAge type-4 or type-5 LSA can
  only leave the database through the end-of-flood path below. **VERIFIED** `[lsa.ex]` lines
  1176–1258, read in full.
- A MaxAge LSA received from a neighbour is removed from the LSDB at the end of
  `ospf_area_flood` — only when the flood was triggered by a reception (`rcvd_nbr_ptr != nil`),
  only when `rxmt_count == 0`, and only when no neighbour of the router is in `Exchange` or
  `Loading`. **VERIFIED** `[area.ex]`.
- `ospf_neighbor_max_age_lsa_handle` runs the purge after a neighbour reaches `Full` (§6.9).

### 8.15 Flooding — `ospf_area_flood` and `ospf_interface_flood`

`ospf_area_flood(area, lsa_list, rcvd_nbr, originated_intf, self_orig, received_from_dr,
is_dest_multicast)`. **VERIFIED** `[area.ex]` lines 1069–1316, read in full.

```
for each interface of the area, in interface-list order:
    build a per-interface list: for each lsa in lsa_list (skip lsa.replace):
        area-scope LSAs (every v2 type) are candidates;
        (v3 Link-LSAs only on the interface they arrived on / were originated on)
        include the LSA iff interface_flood(area, interface, lsa, ...) returns true
    while the per-interface list is non-empty:
        open one LS Update packet (self-originated ones get a freshly built header)
        for each LSA, in list order:
            if lsa.age != MaxAge: lsa.age += (int) interface.transmit_delay
            if self_orig: write statistic "LSA Origination Rate" (1 then 0)
            add the LSA to the packet
            if the next LSA would make size(pk) > interface.mtu*8 - size(next LSA): break
        send the packet (MANET: after Uniform(0,0.1) s; otherwise immediately)
if rcvd_nbr != nil:
    for each LSA taken off the list: if age == MaxAge and rxmt_count == 0
        and no neighbour is in Exchange/Loading: remove it from the database
```

`ospf_interface_flood` decides, per interface, both *whether to flood* and *what to put on
retransmission lists and acknowledge*. **VERIFIED** `[intf.ex]` lines 1516–1885, read in full.
Non-MANET logic in our own words:

```
if interface state == Down: return false

rxmt_added := false
for each neighbour of the interface, in list order:
    if neighbour state < Exchange: continue
    req := lookup this LSA on the neighbour's LS-request list
    if neighbour state in {Exchange, Loading} and req != nil:
        c := compare(lsa, req)
        if c == -1: continue                       # ours is older than what it asked for
        remove req from the LS-request list
        if req was on the neighbour's pending_req list:
            remove it; if pending_req is now empty:
                cancel the neighbour's rxmt_timer; destroy its stored last message
                if the LS-request list is still non-empty:
                    send the next LS-Request packet, filled to the MTU exactly as in §6.7
                    (max_lsr_headers = (mtu*8 - lsr_header_size)/96, 96 bits per entry,
                     each requested header also appended to pending_req, rxmt armed)
        destroy req
        if c == 0: continue                        # same instance: nothing more to do
    if not self_orig and neighbour == the neighbour we got it from: continue
    add the LSA to that neighbour's LS-retransmission list
    if the neighbour has no pending lsa_rxmt_timer:
        arm it at now + interface.retransmit_interval        # NOTE: no jitter on this path
    rxmt_added := true

for each neighbour of the interface:
    if state == Loading and its LS-request list is now empty:
        cancel rxmt_timer, destroy the stored last message, invoke it with Load_Done

if not rxmt_added:
    if not self_orig and this is the receiving interface:
        if interface state == Backup: send a DELAYED ack only if it came from the DR
        else:                         send a DELAYED ack
    return false                                   # do not flood out of this interface

if not self_orig and this is the receiving interface:
    if it came from the DR or from the BDR:
        if interface state == Backup: delayed ack only if it came from the DR
        else:                         delayed ack
        return false
    if interface state == Backup: return false     # the DR will flood it; no ack
return true
```

Note the asymmetry in the second-to-last block: when the interface is `Backup` and the LSA came
from a router that is neither DR nor BDR, OPNET floods nothing **and sends no acknowledgement at
all** — the DR is expected to take over. **VERIFIED** `[intf.ex]`.

Destination address chosen by `ospf_interface_message_adj_send` (**VERIFIED** `[intf.ex]` lines
681–780):

| interface type / state | destination |
|---|---|
| `Pt_To_Pt`, `MANET` | `224.0.0.5` (AllSPFRouters) |
| `Broadcast` and state `DR` or `Backup` | `224.0.0.5` |
| `Broadcast` in **any other** state (`DR_Other`, and also `Waiting` / `Down`) | **`224.0.0.6` (AllDRRouters)** — the code's test is `DR || Backup`, with everything else falling into the AllDRRouters branch, so this is not specific to `DR_Other` |
| `Non_Broadcast`, `Pt_To_Multi_Pt` | successive unicasts to each adjacent neighbour |

### 8.16 Acknowledgements

**VERIFIED** `[lsa.ex]` lines 1670–1840, read in full.

| kind | function | behaviour |
|---|---|---|
| direct, immediate | `ospf_lsa_ack_direct_send` | build an LS Ack carrying exactly this one header, set `LSA_header_list` size to 160 bits, unicast it to the neighbour (no retransmission), write statistic "LSA Acknowledgement Rate" |
| delayed | `ospf_lsa_ack_delayed_send` | append a **copy of the header** to the **interface's** `delayed_ack_list`; if the list was empty, arm a one-shot timer at `now + Uniform(0,1.0) + retransmit_interval/2` (MANET: `now + 1 + Uniform(0,0.2)`) |
| delayed timer firing | `ospf_lsa_ack_delay_timer_handler` | `max_lsack_headers = (mtu*8 - lsack_header_size(184)) / 160`; then, **while the list is non-empty**, build one LS Ack per batch of at most that many headers, set the field size to `n*160` bits, send it with `ospf_interface_message_adj_send` (i.e. to the multicast group, not unicast), and write the ack statistic once per packet |

Two things to copy exactly: the delayed-ack list belongs to the **interface**, not the neighbour,
even though the API takes a neighbour; and the delayed acks go out **multicast** via the adjacency
send path while direct acks go out **unicast**.

### 8.17 LSA installation (`ospf_area_lsa_install`)

**VERIFIED** `[area.ex]` line 528 onwards (read). It replaces any existing instance with the same
(type, Link State ID, Advertising Router) in the right per-area list (or the router-wide AS-external
list for type 5), sets `timestamp = now`, writes the "LSA Installation Rate" statistic, purges
equal-or-older copies from every neighbour's retransmission list
(`ospf_lsa_neighbor_rxmt_list_purge`), and then does something different per LSA type.

Only the `Router_Links` and `Network_Links` arms (and OSPFv3's `Intra_Area_Prefix_Links`) mark the
routing table dirty and schedule SPF when SPF is LSA-driven. A `Network_Summary_Links`,
`ASBR_Summary_Links` or `AS_External_Links` installation instead calls the single-LSA form of
`ospf_rte_table_inter_area_rtes_add` / `..._inter_area_external_rtes_add`, which updates the
**current** version of the route and IP's table directly and schedules no calculation; a MaxAge
instance, or a summary this router originated itself, does not even do that. **VERIFIED**
`[area.ex]`, read in full. §20.11 says what our port does instead, and why the difference matters
for whether an ABR ever settles.

### 8.18 Deferred ("lazy") origination

`ospf_lsa_lazy_generate(interface, code)` is the handler scheduled by §5.10 and §6.10 with
interrupt code 1 (interface-triggered) or 2 (neighbour-triggered). It builds the router-LSA (and the
network-LSA when the interface is DR) and floods them in one pass, so that several adjacency changes
in the same instant produce **one** router-LSA. Pending events are cancelled and rescheduled, so the
origination always happens at most once per `(interface, instant)`.
**VERIFIED** `[intf.c] [nbr.c]` (the scheduling sites) and the declaration in `[lsa.h]`.

---

## 9. Link-state database and SPF

### 9.1 Where the database lives

**VERIFIED** `[defs.h]`. There is no single LSDB object; the database is a set of plain lists:

| list | owner | holds |
|---|---|---|
| `OspfT_Area.router_lsa_list_ptr` | area | type 1 |
| `OspfT_Area.network_lsa_list_ptr` | area | type 2 |
| `OspfT_Area.summary_lsa_list_ptr` | area | type 3 |
| `OspfT_Area.asbr_summary_lsa_list_ptr` | area | type 4 |
| `OspfT_Router.as_external_lsa_list_ptr` | router | type 5, received |
| `OspfT_Router.static_as_external_lsa_list_ptr` | router | type 5, originated from `External Route Information` |
| `OspfT_Router.remove_lsa_list_ptr` | router | the LSA garbage collector, emptied at the end of each routing-table calculation (`ospf_empty_lsa_garbage_collector`) |
| `OspfT_Area.intra_area_prefix_lsa_list_ptr`, `inter_area_prefix_lsa_list_ptr`, `inter_area_router_lsa_list_ptr`, `OspfT_Interface.link_lsa_list_ptr` | — | OSPFv3 only |

Lookup is linear by (Link State ID, Advertising Router, type) — `ospf_lsa_area_lookup` /
`ospf_lsa_lookup`. There is no hash index on the database; only the Dijkstra graph builds one.
**VERIFIED** `[lsa.h] [lsa.ex] [djk.ex]`.

### 9.2 The routing table (`OspfT_Rte_Table`)

**VERIFIED** `[defs.h] [rte.h]`.

| field | meaning |
|---|---|
| `ptree_ptr_array` | one prefix tree per address family (v4, v6); each node carries an `OspfT_Ptree_Info` that is either a single route or a *list* of routes for that prefix |
| `admin_intra_area`, `admin_inter_area`, `admin_external` | administrative distances, from the three `Administrative Weight (...)` attributes, default **110** each (§12) |
| `routeproc_id` | the IP routing-process id this OSPF process owns |
| `dirty_flag` | the table needs recalculation |
| `last_calc_time`, `next_sched_time` | SPF scheduling (§9.6) |
| `ip_rte_table_ptr` | the IP forwarding table or VRF this OSPF table feeds |
| `ospf_per_prefix_distance_array_pptr` / `_size` | the per-prefix `Administrative Weight (Prefix)` overrides |

`OspfT_Rte_Entry` (**VERIFIED** `[rte.h]`): `route_dest_type`
(`Network` / `ABR` / `ASBR` / `Invalid`), `additional_route_dest_type` (so one entry can be both
ABR and ASBR), `dest_prefix`, `area_id`, `path_type`
(`Intra_Area` / `Inter_Area` / `Type_1_External` / `Type_2_External`), `cost`, `path_list_ptr`
(the equal-cost paths), and `new_rte_entry_ptr`.

`OspfT_Rte_Path`: `next_hop`, `adv_router`, `link_name` (an MPLS LSP name when the path is an IGP
shortcut), `out_intf_index`.

**The two-version trick.** Each route entry holds two instances of itself: the one in force and
the one an SPF run is building (`new_rte_entry_ptr`). An SPF run writes the second only; afterwards
`ospf_rte_ptree_and_ip_rte_update` "corroborates" the new version against the current one and
pushes only the **difference** into the IP forwarding table, then resets the new version to nil.
That is how OPNET makes route installation incremental. **VERIFIED** `[rte.ex]`
`ospf_rte_table_calc` (the long comment and the call sequence), `ospf_rte_paths_corroborate`,
`ospf_rte_table_stale_entries_clear`.

### 9.3 Graph construction (`ospf_djk_area_graph_build`)

**VERIFIED** `[djk.ex]` lines 260–660, read in full.

Node kinds (`OspfT_Djk_Node_Type`, **VERIFIED** `[djk.h]`): `Router` = 1, `Transit_Net` = 2,
`Stub_Net` = 3, `All` = 4.

```
build(area):
    g := new PRG graph
    hash table size := ceil(log2(2*|router_lsa_list| + |network_lsa_list| + 1)) + 1   # power of two
    for each router-LSA in area.router_lsa_list (list order):
        add a Router vertex keyed by (Router, lsa.link_state_id)
        if the LSA has the V bit set: area.transit_capability := true
    for each network-LSA in area.network_lsa_list (list order):
        add a Transit_Net vertex keyed by (Transit_Net, lsa.link_state_id)
    add_edges(g, area)                # also creates the Stub_Net vertices
    store area as the graph's client state
```

`add_edges` walks every vertex in the graph's vertex vector and, for each **Router** vertex, calls
`router_edges_add`:

```
router_edges_add(g, router_vertex, router_lsa):
    for each link entry in the LSA's link list (list order):
        if link.link_id == INVALID: continue                   # skip unusable link entries
        case link.link_type:
          Point_To_Point, Virtual_Link:
                dest := lookup(Router, link.link_id)
          Transit_Net:
                net := lookup(Transit_Net, link.link_id)
                if net exists:
                    # OPNET turns the transit network into a full mesh of point-to-point edges
                    for each router R listed in the network-LSA of net, excluding this router:
                        rv := lookup(Router, R)
                        if rv: add a SIMPLEX edge router_vertex -> rv with this link entry
                               as client state
                dest := net
          Stub_Net (default):
                dest := lookup(Stub_Net, link.link_id)
                if dest does not exist:
                    build a FAKE network-LSA whose link_state_id is **link.link_id** (the stub
                       prefix) and whose advertising router_id is this router's router id, with
                       network_mask = link.link_data, and add a Stub_Net vertex for it
        if dest == nil: continue
        add a SIMPLEX edge router_vertex -> dest, client state = this link entry
```

Three points:

- The "point-to-multipoint" mesh edges exist **in addition to** the router→network edge, so that
  the next hop can be read straight off one edge. **VERIFIED** `[djk.ex]` (and the comment says
  exactly that).
- Every vertex is keyed in the hash table and compared by **its LSA's `link_state_id`** plus the
  node type (`ospf_djk_graph_vertex_create`, `ospf_djk_graph_vertices_equal`), which is why the
  synthetic stub LSA must carry the *prefix* as its `link_state_id`: the router id goes in the
  advertising-router field. Getting these two the wrong way round makes every stub network collapse
  onto one vertex per router and the model then aborts with a duplicate-vertex error.
  **VERIFIED** `[djk.ex]` lines 111–147 and 560–575.
- Stub networks get vertices lazily, from the router-LSA's link entries, and their "network-LSA"
  is synthetic. Note that creating that synthetic header **consumes a global LSA sequence number**
  (`ospf_lsa_header_create`), so an SPF run advances `OspfI_Lsa_Seq_Num`. Our port must either
  reproduce that or decouple the counter (§17).
- `ospf_djk_graph_network_edges_add` exists but `add_edges` never calls it for a `Transit_Net`
  vertex (the loop only dispatches on `Router`); network→router reachability comes from the mesh
  edges instead. **VERIFIED** `[djk.ex]`.

### 9.4 Edge weights

**VERIFIED** `[djk.ex]` `ospf_djk_graph_edge_weights_set`:

```
for each edge:
    when the edge leaves a Router vertex:
        weight := (double) link_entry.link_cost          # from the router-LSA link entry
        (0.0 when the edge has no link entry as client state)
    else:
        weight := 0.0                                    # network -> router costs nothing
```

### 9.5 Dijkstra and the "consider" rule

OPNET does not hand-roll Dijkstra; it uses the generic `prg_djk_*` package:
`prg_djk_graph_init`, then the weights, then a registered "consider" callback, then
`prg_djk_graph_cache_enable`, then `prg_djk_single_source_compute(root_vertex)`. Afterwards it
reads `prg_djk_next_hops_get(root, v)` (a **vector of first-hop edges**, which is where equal-cost
multipath comes from) and `prg_djk_path_cost_get(root, v)`.
**VERIFIED** `[djk.ex] [rte.ex]`.

The OSPF-specific part is the consider callback, which is the bidirectionality check RFC 2328 §16.1
describes. **VERIFIED** `[djk.ex]` `ospf_djk_shorter_path_consider_proc`, read in full:

```
consider(from, to, edge, old, new):
    if from.node_type != Router:        return IGNORE      # cannot route through a network
    if to.node_type   != Router:        return ACCEPT      # stub/transit nets need no reverse edge
    if a simplex edge to -> from exists: return ACCEPT     # both are routers: need bidirectionality
    return IGNORE
```

Our port must supply the same hook to its own Dijkstra, and must break ties the same way
`prg_djk` does. What `prg_djk` does on an exact tie is **UNVERIFIED** (the package is kernel code,
not model code, and is not in `~/opnet_std/std`); see §19.

### 9.6 SPF scheduling — delay, hold time, periodic vs LSA-driven

Two styles, from the attribute `SPF Calculation Parameters.Style`
(default **"LSA Driven"**, the other value is "Periodic"). **VERIFIED** `[v2.c]` lines 473–495,
`[attr]`.

```
read:  style := Style
       if style == LSA Driven:  router.spf_calc_delay := Delay        # attribute, default 5 s
       else:                    router.spf_calc_delay := -1           # the "periodic" marker
       router.spf_hold_time := Hold Time                              # attribute, default 10 s
```

So `spf_calc_delay == -1` *means* "periodic". **VERIFIED** `[v2.c] [proc.c] [lsa.ex]`.

**LSA-driven** (`ospf_lsa_spf_calc_schedule`, **VERIFIED** `[lsa.ex]` lines 2625–2677):

```
if router.spf_calc_delay == -1: return                               # periodic: nothing to do
now := sim_time()
if rte_table.next_sched_time <= now:                                 # none pending
    next := now + spf_calc_delay
    elapsed := now - rte_table.last_calc_time
    if spf_hold_time > elapsed + 0.001:                              # 1 ms slack, deliberate
        next := rte_table.last_calc_time + spf_hold_time
    schedule a PROCESS interrupt to router.proc_handle at `next` with code OSPFC_SPF_CALC_CODE (60)
    rte_table.next_sched_time := next
```

Callers: `ospf_area_lsa_install`, `ospf_lsa_max_age_purge`, and the root process on an MPLS
interrupt. The `+0.001` slack is a deliberate guard against platform floating-point differences and
must be reproduced, or hold-time boundaries will land differently.

**Periodic** (**VERIFIED** `[proc.c]` `ospf_routing_table_calc`): after each calculation, the
process schedules a **self** interrupt at `now + spf_hold_time` with code 60 and sets
`next_sched_time` accordingly. So in periodic style the SPF period *is* `Hold Time`.

In both styles `ospf_routing_table_calc` does nothing at all when `OSPF Sim Efficiency` is enabled
and `now > OSPF Stop Time`. **VERIFIED** `[proc.c]`.

### 9.7 Full SPF, not incremental

`ospf_rte_table_calc` is the only SPF entry point and it always rebuilds the whole graph for
**every** area the router is in. It returns immediately when `rte_table.dirty_flag` is false.
There is no incremental Dijkstra. **VERIFIED** `[rte.ex]` lines 129–420, read in full.

What *is* incremental is (a) the push into IP's forwarding table (§9.2) and (b) the
reaction to a single arriving summary or AS-external LSA, which can add routes without a full SPF:
`ospf_rte_table_inter_area_rtes_add` and `ospf_rte_table_inter_area_external_rtes_add` both take a
`dest_id` and process one LSA only when it is set. **VERIFIED** `[rte.ex]` (the
`processing_one_lsa_only` flag).

Order of the whole calculation (**VERIFIED** `[rte.ex]` `ospf_rte_table_calc`, read in full):

```
if not dirty_flag: return
last_calc_time := now
deactivate all configured area address ranges
if MPLS LSPs originate here: collect them -> use_igp_shortcuts
for each area of the router, in area-list order:
    free the previous CSPF graphs
    graph := build(area)
    if CSPF is enabled and this is the FIRST area: keep the graph, build the CSPF cost/delay graphs
    setup_for_djk(graph)                                   # init, weights, consider proc, cache
    root := lookup(Router, this router's router id)
    if single_source_compute(root) fails: warn, next area
    node_entries_add(root, ...)                            # §9.8  (or the IGP-shortcut variant)
    corroborate the intra-area routes into the ptree and IP
    empty the temporary intra-area list
    destroy the graph unless CSPF kept it; destroy the hash table
activate the area address ranges that now have routes
inter_area_rtes_add(ASBR-Summary)   ; corroborate                     # type 4 first
inter_area_rtes_add(Network-Summary); corroborate                     # then type 3
transit_area_rtes_add(Network-Summary)                                # §10.5
transit_area_rtes_add(ASBR-Summary)
clear route entries with no valid next hop
inter_area_external_rtes_add()      ; corroborate                     # type 5
clear stale entries (v4 then v6)
dirty_flag := false
flush summary LSAs whose destinations are gone       # ospf_rte_table_summary_lsa_flush, §10.4
if this router is an ABR: generate the summary LSAs                   # §10.4
```

The ordering is load-bearing: type-4 routes must exist before type-5 LSAs can be costed, and the
external pass must come after the "clear invalid entries" pass.

### 9.8 Turning the shortest-path tree into routes (`ospf_rte_table_node_entries_add`)

**VERIFIED** `[rte.ex]` lines 429–700, read in full.

```
for each vertex v in the graph's vertex vector (vector order):
    lsa := v's LSA
    if lsa.type is neither Network_Links nor Router_Links: continue
    is_abr  := router-LSA B bit        # 0 for a network-LSA
    is_asbr := router-LSA E bit
    if lsa.type == Router_Links and not is_abr and not is_asbr: continue   # plain routers skipped
    if v == root and not is_asbr: continue                                 # self skipped
    if the LSA is a stub network of a LOCAL point-to-multipoint interface: continue
    hops := next_hops(root, v)
    if hops is empty: continue
    cost := (int) path_cost(root, v)
    if cost == -1: continue
    case:
      network-LSA:   dest := lsa.link_state_id masked with lsa.network_mask
                     mask := lsa.network_mask
                     dest_type := Network
      router-LSA, is_abr:  dest := lsa.link_state_id (the router id)
                           mask := /32
                           dest_type := ABR ; if also is_asbr: additional := ASBR
      router-LSA, is_asbr: dest := lsa.link_state_id ; mask := /32 ; dest_type := ASBR
    nh, out_if := next_hop_of(hops[0])
    if nh is INVALID: cost := OPC_INT_INFINITY        # keep the entry, let transit areas fix it
    entry := entry_add(..., dest, mask, area_id, nh, out_if, path_type = Intra_Area, cost,
                       adv_router = lsa.router_id)
    add entry to the corroboration list unless an entry for the same (dest, mask, type) is there
    admin := admin_intra_area / admin_inter_area / admin_external by entry.path_type
    for i in 1 .. |hops|-1:                       # the remaining equal-cost paths
        nh, out_if := next_hop_of(hops[i])
        path_insert(entry, nh, out_if, adv_router, admin)
    if dest_type == ABR and a virtual link to lsa.router_id exists through this area:
        set the virtual interface's own and neighbour addresses from the first path
        virtual interface cost := cost                 # inherited from the intra-area cost
        if the virtual interface is not up: invoke it with Intf_Up
```

Consequences to copy:

- **Only networks, ABRs and ASBRs get routing-table entries from the SPF tree.** A plain
  intra-area router is a transit vertex, never a destination. Host routes to router IDs exist only
  for ABRs and ASBRs.
- **Equal-cost multipath** comes entirely from `prg_djk_next_hops_get` returning more than one
  first-hop edge; OPNET imposes no maximum and does not sort the paths. The IP layer then picks a
  next hop among them (in our port, with probability proportional to `1/metric`, see
  `sim/docs/ip.md`).
- The `/32` mask for ABR/ASBR entries is built with `inet_smask_from_length_create(IPC_ADDR_STR_LEN)`
  and `IPC_ADDR_STR_LEN` is **32** — a string-length constant used as a prefix length. The result
  is the intended /32, but only by coincidence. **VERIFIED** `[rte.ex]`,
  `include/ip_addr_v4.h:32`.
- An unreachable next hop does not delete the entry; the cost is set to `OPC_INT_INFINITY` so the
  transit-area pass can still improve it.

### 9.9 Next hop from an edge (`ospf_rte_table_node_next_hop_get`)

**VERIFIED** `[rte.ex]` lines 705–800, read in full. It takes the edge's **far** vertex
(`prg_edge_vertex_b_get`) and branches on its node type:

- **far vertex is not a Router** (a stub or transit network, i.e. a directly connected network):
  the next hop is the network LSA's own `link_state_id` — the network address for a stub net, the
  DR's interface address for a transit net — and the outgoing interface index comes from a
  local-network lookup (`inet_rte_addr_local_network`). This is the branch that gives a router
  entries for its *own* connected subnets.
- **far vertex is a Router**: the edge's client state (the router-LSA link entry) supplies
  `link_data` = the advertising router's interface address on that link; the local
  `OspfT_Interface` is found by that address, and the next hop is then the neighbour's address on
  that interface — looked up by router id for a `Point_To_Point` link entry, and by the attached
  transit network for a `Transit_Net` entry. If no local interface matches `link_data` the function
  returns `INETC_ADDRESS_INVALID`, which is what makes §9.8's infinite-cost case happen.

For a transit-net link the mesh edge created in §9.3 is what makes the far end a router, so the
next hop is that router's interface address on the transit network.

### 9.10 Cost formula and reference bandwidth (summary)

```
interface cost = configured Cost, if not "Auto Calculate"
               = clamp(1, 65535, floor(Reference Bandwidth[bit/s] / interface bandwidth[bit/s]))
```

with `Reference Bandwidth` default **100 Mbps = 1e8 bit/s** and the interface bandwidth taken from
IP's per-interface `bandwidth` user metric, which is configured in **kbit/s** and multiplied by
1000. **VERIFIED** `[intf.c] [attr]`. Worked values: 10 Mbit/s → 10, 100 Mbit/s → 1,
1 Gbit/s → 1 (clamped up from 0), 1.544 Mbit/s → 64, 64 kbit/s → 1562.

Loopback links cost **1**, or **0** when IP's `vendor_name` is the literal string
`"Juniper Networks"`. **VERIFIED** `[area.ex]`.

### 9.11 LSDB export

Two debug paths, both producing the same text through `ospf_lsa_print`:
`ospf_lsdb_ltrace_print` (trace tag `ospf_ls_database`, a 256 KiB buffer, line by line) and
`ospf_lsdb_export_print` → `ospf_lsdb_export_log_write` (notification log category Protocol,
subcategory `LSDB_Export`, buffer cap `OSPFC_MAX_LSDB_LEN` = 1 MiB). The per-LSA line is
`LSA Type: <name>, Link State ID: <a>, Adv Router ID: <b> Sequence Number: <n>, LSA Age: <n|MaxAge>`
followed by the type-specific body and a blank line. **VERIFIED** `[lsa.ex]`.

---

## 10. Areas, summarisation, external routes, virtual links

### 10.1 The area object

An area is a C structure, not a process (§1). **VERIFIED** `[defs.h]`. Beyond the LSA lists
(§9.1) it holds: `area_id`, `area_index` (a contiguous index for the per-area statistics, mapped
through `global_ospf_area_table`), `area_type`, `default_cost`, `interface_list_ptr`,
`virtual_link_list_ptr`, `address_list_ptr` (the advertised ranges), `hidden_addr_list_ptr` (the
ranges *not* advertised), `loopback_intf_list_ptr`, `transit_capability`, `parent_router_ptr`,
`cost_graph_ptr`, and the two MinLSInterval regeneration event handles.

`OspfT_Area_Range` is `{ InetT_Address_Range* addr_range_ptr; Boolean active; }`; `active` is
recomputed every SPF run by `ospf_rte_table_areas_deactivate` / `..._activate`, which mark a range
active iff the routing table has at least one entry inside it. Only active ranges are summarised.
**VERIFIED** `[defs.h] [rte.ex]`.

### 10.2 Area types actually implemented

`OspfT_Area_Type` has exactly three values: `Normal` = 0, `Stub` = 1, `Totally_Stub` = 2.
**VERIFIED** `[defs.h]`, whose comment says in so many words that the NSSA and NSSA-Totally-Stub
enumerants are deliberately absent because those area types are not supported, and that the enum
values match the attribute's symbol values.

| behaviour | Normal | Stub | Totally Stub |
|---|---|---|---|
| E bit set in Hello and DD `options` | yes | no | no |
| router-LSA E (ASBR) bit may be set | yes | **never** | **never** |
| ABR injects a default Summary-LSA (type 3, 0.0.0.0/0, cost = the area's `default_cost`) | no | **yes** | **yes** |
| other type-3 summaries flooded in | yes | yes | **no** |
| type-5 AS-external LSAs flooded in | yes | no (not modelled as a filter — see below) | no |

**VERIFIED** `[area.ex]` (the ASBR-bit suppression), `[rte.ex]` `ospf_rte_table_summary_lsa_generate`
(the default summary and the `continue` that skips all other summaries in a Totally Stub area),
`[proc.c]` (the Hello E-bit consistency check).

The Hello/DD E-bit check is strict in both directions: a Hello whose E bit is set arriving on an
interface in a Stub or Totally Stub area is **dropped with a warning**, and so is a Hello whose E
bit is clear arriving on an interface in a Normal area. **VERIFIED** `[proc.c]`
`ospf_hello_message_rcvd`. In `Exchange`, `Loading` and `Full`, a DD whose `options` differ from
the value recorded for the neighbour raises `Seq_Num_Mismatch`. **VERIFIED** `[proc.c]`.

### 10.3 NSSA: configurable in the GUI, absent from the model

The `Area Type` attribute offers five symbols — `Normal`, `Stub Area`, `Totally Stub Area`,
`Not-So-Stubby-Area (NSSA)`, `NSSA Totally Stub Area` — with per-symbol help text describing
type-7 LSAs. **VERIFIED** `[attr]`. But:

- `OspfT_Area_Type` stops at 2, so selecting NSSA yields an `area_type` of 3 or 4 that matches
  **none** of the model's comparisons: such an area behaves like a Normal area everywhere except
  that `area_type != OspfC_Area_Type_Normal` suppresses the E bit, which makes every Hello it
  sends be rejected by Normal-area neighbours and vice versa;
- there is no type-7 LSA: `OspfT_Lsa_Type` value 7 is the v3 `Inter_Area_Router` LSA, and
  `ospf_lsa_create` fatal-errors on any type outside 1–5 for v2;
- `grep -rin nssa` over the whole OSPF source finds **only the two comment lines in
  `ospf_defs.h`** — no translation code, no `Redistribute into NSSA` handling.

**VERIFIED** `[defs.h] [lsa.h] [lsa.ex]`, directory-wide grep. Our port should refuse an NSSA
configuration outright rather than reproduce this.

### 10.4 Summarisation and summary-LSA origination

`ospf_rte_table_summary_lsa_generate(router, family)`, run at the end of every SPF **only when the
router is an ABR**. **VERIFIED** `[rte.ex]` lines 5934–6080 (read) and the call site in
`ospf_rte_table_calc`.

```
for each area of the router (area-list order):
    if area.type in {Stub, Totally_Stub}:
        build a type-3 LSA: link_state_id = 0.0.0.0, network_mask = 0.0.0.0,
                            network_cost = area.default_cost
        install it, flood it into the area
        if area.type == Totally_Stub: continue        # nothing else is summarised into it
    candidates := ospf_area_summary_lsa_generate(area_list, area.area_id, router_id)
    for each routing-table entry (prefix-tree order; a prefix with several routes is walked
            from the end of its route list backwards):
        originate a type-3 summary into THIS area iff
            entry.route_dest_type == Network
            and entry.area_id != area.area_id          # never summarise an area into itself
            and entry.path_type is neither Type_1_External nor Type_2_External
        inter-area entries are always summarised;
        intra-area entries are summarised according to the area's configured address ranges
    ... and type-4 (ASBR-Summary) LSAs for entries whose dest type is ASBR
```

`ospf_rte_table_summary_lsa_flush(router, version)` runs **before** the generation pass and
MaxAge-flushes summary LSAs this router originated whose destination is no longer reachable.
**VERIFIED** `[rte.ex]` line 5800 onwards.

The configuration side is the `Area Summarization` table: per area a list of ranges with
`Address`, `Subnet Mask/Prefix Length` and `Status`, where `Status` decides whether the range goes
on `address_list_ptr` (advertise the aggregate) or `hidden_addr_list_ptr` (advertise nothing).
**VERIFIED** `[v2.c]` lines 1584–1650, `[attr]`.

### 10.5 Inter-area routes

`ospf_rte_table_inter_area_rtes_add(router, …, summary_lsa_type, …)`. **VERIFIED** `[rte.ex]` lines
1008–1760 (header, area selection and the cost arithmetic read).

- **Which area's summaries are read**: if the router is an ABR, **only the backbone area's**;
  otherwise the single active area's. If the router is an ABR with no backbone attachment, no
  inter-area routes are added at all. **VERIFIED** `[rte.ex]`.
- **Cost**: `inter_area_cost = cost(ABR entry) + summary_lsa.network_cost`, where the ABR entry is
  the routing-table entry for the LSA's advertising router. When no such entry exists the cost is
  set to `OPC_INT_INFINITY` so that the transit-area pass can still fix it.
  **VERIFIED** `[rte.ex]`.
- Entries get `path_type = Inter_Area` and therefore administrative distance
  `admin_inter_area` (default 110).

`ospf_rte_table_transit_area_rtes_add(router, cmn_table, summary_lsa_type)` is RFC 2328 §16.3: for
each **transit** area attached to this router (an area whose `transit_capability` was set because a
router-LSA in it had the V bit), look for a shorter path to an already-known inter-area destination
through that area and replace the entry if one exists. Run twice, for type-3 then type-4.
**VERIFIED** `[rte.ex]` line 1760 onwards and the call sites in `ospf_rte_table_calc`.

### 10.6 External routes and the E1/E2 metric types

`ospf_rte_table_inter_area_external_rtes_add`. **VERIFIED** `[rte.ex]` lines 1950–2140, read.

```
for each AS-external LSA on the router-wide list (list order):
    if lsa.router_id == our router id: continue                 # never use our own
    fwd := lsa.forwarding_address
    key := (fwd is 0.0.0.0) ? lsa.router_id : fwd                # the ADVERTISING ASBR, or fwd
    base := entry_find(key, /32, dest_type = ASBR)
    if base == nil:
        base := entry_find(key, /32, dest_type = ABR)            # FALLBACK to the ABR entry
    if base == nil: continue                                     # unreachable
    if this is a full calc and base.new_rte_entry_ptr == nil: continue   # stale ASBR entry
    if metric type is Type_1 (E1):
        cost      := base.cost + lsa.network_cost                # intra-AS cost IS added
        path_type := Type_1_External
    else                 (E2):
        cost      := lsa.network_cost                            # intra-AS cost is NOT added
        path_type := Type_2_External
    add/replace the routing-table entry with that cost, next hops taken from `base`'s paths
```

Both external path types get administrative distance `admin_external` (default 110). The route tag
is not modelled (§8.10), so OPNET cannot filter on it. **VERIFIED** `[rte.ex]` lines 2040–2140,
`[lsa.h]`.

Two details that are easy to miss: the lookup is always an exact **/32** match
(`INETC_SMASK_IPV4_HOST`), tried first with destination type `ASBR` and then, if that fails, with
destination type `ABR` — so an ASBR that this router only knows as an ABR still yields external
routes; and at full-calculation time an entry whose `new_rte_entry_ptr` is nil is treated as stale
and skipped, because the corroboration pass is about to delete it. **VERIFIED** `[rte.ex]`.

### 10.7 Origination of external routes

Three sources, all producing type-5 LSAs:

1. **`External Route Information`** rows: `Destination Address`, `Destination Mask`, `Cost`,
   `Metric Type` (default `Type 2`), `Forwarding Address` (default `None` = 0.0.0.0). Read at init,
   kept on `static_as_external_lsa_list_ptr`. **VERIFIED** `[v2.c]` lines 1253–1290, `[attr]`.
2. **Redistribution** from other routing protocols, through the per-process `Redistribution`
   attribute tree: `Default Metric` (default **"Not Configured"**, help text says the "Enabled"
   shorthand applies metric **20**), per-protocol rows for Directly Connected, Static, IGRP, EIGRP,
   IS-IS, BGP, RIP (each default `Redistribute w/ Default`), `Metric`, `Metric Type`,
   `Route Map / Route Policy`, and `Redistribution Limit`. The redistribution interrupt is
   `IPC_EXT_RTE_REMOTE_INTRPT_CODE` and is cached when it arrives before `Start Time` (§4).
   **VERIFIED** `[v2.c]` lines 992–1215, `[proc.c]`, `[attr]`.
3. **Default route origination**, per process: `Default Route Information.Status` with symbols
   `Do not Originate` (default), `Originate` and `Originate Always`, plus `Metric` (default 1,
   symbol 20 offered) and `Metric Type` (default `External Type 2`). The attribute's own help text
   says, in effect, that **only `Originate Always` has any effect in a discrete-event run and that
   nothing is originated when the status is `Originate`** — i.e. the conditional form is a
   documented no-op. **VERIFIED** `[attr]`, and `[v2.c]` reads `Status`, `Metric`, `Metric Type` with the
   constants `OSPFC_DEFAULT_ROUTE_DO_NOT_ORIGINATE/_ORIGINATE/_ORIGINATE_ALWAYS` = 0/1/2.

`ospf_default_route_lsa_originate` (**VERIFIED** `[proc.c]` lines 4756–4860): first
`ospf_asbr_announcement_originate` — which re-originates the router-LSA with the ASBR bit into
every connected area, **once per node**, guarded by
`router.options & OSPFC_MSG_ROUTER_LINKS_ASBR_SET` — then one type-5 LSA for 0.0.0.0/0 with
mask length 0, forwarding address 0.0.0.0, the configured metric and metric type; it is installed
**once** (the list is router-wide) and then flooded into **every** connected area in turn.

### 10.8 Virtual links

Configuration: the per-process `Virtual Links` table, read at init. Attributes per row:
`Transit Area`, `Neighbor Router ID`, `Retransmission Interval`, `Hello Interval`,
`Router Dead Interval`. **VERIFIED** `[v2.c]` lines 1707–1770, and the defaults in `[attr]`
(the virtual-link timer defaults appear at the same offsets as the interface ones:
Hello 10 s, Dead 40 s, Retransmission 5 s).

Data: `OspfT_Virtual_Link_Info { neighbor_router_id; transit_area_ptr; virtual_ospf_intf_ptr;
virtual_interface_up; }`. **VERIFIED** `[defs.h]`.

Lifecycle (**VERIFIED** `[vl.ex] [vintf.c] [rte.ex]`):

1. At init, for each configured row a **virtual `OspfT_Interface`** is created with
   `interface_type = Virtual_Link`, put on the **backbone** area's interface list, and given a
   process of model `ospf_virtual_interface_v2`. The process is first invoked with `Intf_Down`, so
   it initialises and sits in `Down`.
2. During each SPF, when an **ABR entry** is added whose router id matches a configured virtual
   link's `Neighbor Router ID` *through the transit area*, OPNET reads the first Dijkstra path to
   that ABR, calls `ospf_virtual_link_intf_addresses_set` to fill in the virtual interface's own
   address and the virtual neighbour's address, sets the **virtual interface's cost to the
   intra-area path cost**, and — if the link was not up — invokes the virtual interface with
   `Intf_Up`.
3. `ospf_virtual_link_endpoint_check(area)` returns true iff some virtual link through that area is
   up **and** its single neighbour is in `Full`; that is what sets the V bit in the router-LSA.

The `ospf_virtual_interface_v2` FSM has **3 states**. **VERIFIED** `[vintf.c]`:

| # | state | kind | entry actions | transitions |
|---|---|---|---|---|
| 0 | `Down` | unforced | `oper_state := Down`; `virtual_link.virtual_interface_up := false`; cancel the hello timer; if the event was `Intf_Down`, invoke the single neighbour with `Kill_Nbr`. **Exit executive**: arm the hello timer at `now + hello_interval` (**no jitter**) | `INTERFACE_UP` → `Point to Point` (tr_0) |
| 1 | `Point to Point` | unforced | `oper_state := Pt_To_Pt`; `virtual_link.virtual_interface_up := true` | `INTERFACE_DOWN` → `Down` (tr_63) |
| 2 | `Init` | forced, no label | read the invoke-info, initialise | forced default → `Down` (tr_61) |

Note the virtual interface's hello timer has **no jitter at all**, unlike the physical one (§5.6,
§5.7). **VERIFIED** `[vintf.c]`.

Packets for a virtual link are recognised by `ospf_rcvd_pkt_header_check`: when the packet's area
id is the **backbone** while the receiving interface belongs to another area, and the router has at
least two areas, the packet is accepted for the virtual interface; a router with fewer than two
areas writes the header-mismatch log and drops it. **VERIFIED** `[proc.c]` lines 4038–4130.

An adjacency over a virtual link is always formed (`adj_eval` returns true for
`Virtual_Link`, §6.3), the router-LSA carries it as a type-4 `Virtual_Link` entry with
`link_id` = the neighbour's router ID and `link_data` = the virtual interface's address (§8.7), and
when such a neighbour changes to/from `Full` a router-LSA is also originated in the **transit
area** (§6.10).

The **flood scope** of that transit-area router-LSA is a quirk worth stating. `ospf_neighbor_state_change`
appends it to the *same* list as the parent area's router-LSA and then issues **one**
`ospf_area_flood` on `parent_interface_ptr->parent_area_ptr` (`[nbr.c]` 408-432, read in full), and
`ospf_area_flood` walks only that area's own interface list (`[area.ex]` 1104-1106). A virtual
interface's parent area is the **backbone**, so the transit area's router-LSA leaves through the
backbone's interfaces, not the transit area's. That is not the RFC-correct scope; it is what the
reference model does, and the set of LSAs each neighbour receives — and therefore the LSDB digests
and the per-area `LSA Origination Rate` samples of a capture — depends on it. Our port reproduces
it (one list, one flood).

---

## 11. Authentication, graceful restart, demand circuits

### 11.1 Authentication: not modelled at all

**VERIFIED** by exhaustive grep. `grep -ril 'authenticat\|auth_type\|md5'` over
`~/opnet_std/std/ospf/` and `~/opnet_std/std/include/ospf*.h` matches exactly **one** file,
`include/ospf_pkt_sup.h`, and exactly **one** line in it — a comment stating that the packet-field
structures model only the fields the model actually uses and that authentication information is
therefore not included.

Consequences:

- no `AuType` and no 64-bit authentication field in any packet structure; the 184-bit
  `header info` field silently accounts for those bytes;
- no `Authentication` attribute anywhere in the OSPF attribute tree (the attribute dump in `[attr]`
  contains no such name);
- no per-area or per-interface authentication configuration, no key ids, no MD5 sequence numbers,
  and no "authentication failure" drop path.

An implementation that adds authentication will diverge from OPNET only in packet size, so our port
should model the bytes (they are already inside the 24-byte header) and treat authentication as a
documented non-feature.

### 11.2 Graceful restart / NSF: not modelled

**VERIFIED** by grep: `grep -in 'graceful\|hitless\|\bnsf\b'` over `ospf/*.c` and
`include/ospf*.h` returns nothing. There are no grace LSAs, no restart signalling and no
"restart in progress" state. What OPNET does have instead is a **failure/recovery** path:

- the root process takes `OPC_INTRPT_FAIL` / `OPC_INTRPT_RECOVER` and calls `ospf_fail_recover()`
  (§3); the per-process FSM has its own `FAILURE_OR_RECOVERY` arc into
  `ospf_failure_recovery()` (§4). **VERIFIED** `[v2.c] [proc.c]`;
- the `Import_rte_table` state explicitly **disables** both interrupt types, so a node whose
  routing table is imported from a file never reacts to failure or recovery.
  **VERIFIED** `[v2.c]`.

### 11.3 Demand circuits: a GUI attribute with no behaviour

The per-area attribute tree contains `Demand Circuit` with symbols `Not Configured` (default),
`Disabled`, `Enabled` and Cisco-style help text. **VERIFIED** `[attr]`. But the string
`"Demand Circuit"` does not appear in any `op_ima_obj_attr_get` call in `[v2.c]` or `[proc.c]`
(the full list of attribute names actually read is in §12), there is no DoNotAge handling, and
since LSAs never age at all (§8.4) the feature would have nothing to suppress. Treat it as
unimplemented. Likewise `MPLS LDP Sync` (`Not Configured` / `Disabled` / `Enabled`) is present in
the attribute tree and not read by the v2 code paths.

### 11.4 What *is* modelled instead of these features

- **`OSPF Sim Efficiency`** (simulation attribute, boolean) together with **`OSPF Stop Time`**
  (simulation attribute, seconds): once `now` passes the stop time, Hellos, the hello timer
  reschedule, the inactivity timer, the message and LSA retransmission timers and the routing-table
  calculation all stop, and packets handed to `ospf_neighbor_message_send` are destroyed instead of
  sent. A notification log entry (`ospfnl_sim_eff_enabled`) explains this. **VERIFIED** `[intf.c]
  [nbr.c] [nbr.ex] [proc.c] [log.ex]`.
- **`IP Routing Table Export/Import`** (simulation attribute, read once by the root process): when
  it says IMPORT, the root process enters `Import_rte_table` and OSPF is inert for the whole run.
  **VERIFIED** `[v2.c]`.
- **`LSP Routing Protocol`** (simulation attribute) and the CSPF/MPLS hooks
  (`cspf_rte_compute`, `"CSPF Graph"`, the TE metric and resource classes in the router-LSA link
  entries, `ip_te_significant_change_notify_register` with factor 10.0). **VERIFIED** `[v2.c]
  [nbr.c] [cspf.ex]`.

---

## 12. Attributes: exact names and defaults

The attribute tree was decoded from `ospf_v2.pr.m` with a length-prefixed-string tokeniser; numeric
defaults stored as IEEE-754 big-endian doubles were decoded by hand at the byte offsets the
tokeniser reported. Every name in the tables below was cross-checked against an
`op_ima_obj_attr_get` call site in `[v2.c]`, `[proc.c]` or `[intf.c]`, so a name here is both
present in the GUI *and* read by the model, unless the row says otherwise.
**VERIFIED** `[attr]` + the named `.pr.c`.

### 12.1 Simulation attributes

| name | type | default | read by | effect |
|---|---|---|---|---|
| `OSPF Sim Efficiency` | boolean | **`Enabled`** — the *declared* GUI default is not in `ospf_v2.pr.m` and is **UNVERIFIED**, but the value the model falls back to when the attribute is missing or unreadable is `OSPFC_SIM_EFF_DEFAULT = OPC_TRUE`, i.e. **on**. **VERIFIED** `[sup.ex]` lines 18–19 and 85–112 | `[v2.c]`, `[sup.ex]`, `[nbr.ex]`, `[intf.c]` | §11.4 |
| `OSPF Stop Time` | double, seconds | **260.0 s** — same caveat: that is `OSPFC_STOP_TIME_DEFAULT`, the model's fall-back, not necessarily the GUI default. **VERIFIED** `[sup.ex]` lines 18 and 114–142 | same | §11.4 |
| `IP Routing Table Export/Import` | symbolic | **UNVERIFIED** | `[v2.c]` | IMPORT ⇒ the root process goes inert (§3) |
| `LSP Routing Protocol` | symbolic | **UNVERIFIED** | `[v2.c]` | which IGP MPLS uses |
| `OSPF Configuration Log Message Limit` | integer | declared default **UNVERIFIED**; the value used when the attribute is absent is **25**. **VERIFIED** `[log.ex]` line 47 | `[log.ex]` | cap on Configuration log entries |
| `OSPF Protocol Log Message Limit` | integer | same, **25** | `[log.ex]` | cap on Protocol log entries |
| `OSPF Results Log Message Limit` | integer | same, **25** — but see the bug below: this attribute is never actually read | `[log.ex]` | cap on Results log entries |
| `OSPF Low-Level Log Message Limit` | integer | same, **25** — same bug | `[log.ex]` | cap on Low-level log entries |

An earlier draft of this spec inferred that simulation efficiency defaults to *off*. That is
wrong, and the consequence matters: unless the scenario sets the attribute, the model's own
fall-back is **efficiency on with a stop time of 260 s**, so Hellos, both retransmission timers,
the inactivity timer and the routing-table calculation all go quiet once simulated time passes
260 s. Two further facts about how the pair is read, both **VERIFIED** `[v2.c]` lines 386–416 and
`[sup.ex]`:

- the read happens **once per simulation** (`sim_attr_find` in `[v2.c]`, plus a per-getter
  `val_already_obtained` cache in `[sup.ex]`); `OSPF Stop Time` is read **only when** efficiency
  came back enabled;
- efficiency is **forced to `Disabled`**, without reading the attribute at all, when
  `mpls_path_list_for_lsps_exists()` is true, because CSPF routing needs OSPF running to the end of
  the run;
- when efficiency ends up enabled, the notification-log entry `ospfnl_sim_eff_enabled` is written
  (§15.2).

The file-scope initialisers of the two globals in `[nbr.ex]` (`Ospf_Stop_Time = 130.0`,
`Ospf_Sim_Efficiency = 1`) are visible but irrelevant: `[v2.c]` overwrites both at `Init` before
any interface exists. **VERIFIED** `[nbr.ex]` lines 67–68.

Note a bug worth *not* reproducing: `ospf_notif_log_handles_init` reads the results and low-level
limits with the **configuration** limit's name (`OSPFC_CONF_LOG_LIMIT`) by copy-paste. **VERIFIED**
`[log.ex]` lines 76–87. The four limit attribute names are the `OSPFC_*_LOG_LIMIT` macros of
`[log.h]` lines 22–25, and the LSDB-export handle uses a hard-coded limit of **1000**, not an
attribute. **VERIFIED** `[log.ex]` line 53.

### 12.2 `OSPF Parameters` (module attribute of the `ospf` module)

**VERIFIED** `[v2.c]` lines 2882–2930. The compound attribute must have **exactly one row** or the
simulation aborts with a fatal error. Its children:

| child | notes |
|---|---|
| `Processes` | a table; one row per OSPF process. The children `[v2.c]` reads from each row are `Process Tag` (string, default **`1`** — **VERIFIED** `[attr]`), `Instance ID` (int32), `VRF Name` (64-char string, default **`None`** — **VERIFIED** `[attr]`), `Version` and `Process Parameters` (§12.3). **`Instance ID` and `Version` are read by `[v2.c]` line 2925/2929 but are not declared anywhere in `ospf_v2.pr.m`** — a grep for the string `Instance ID` over all of `~/opnet_std/std` matches only `[v2.c]` and `[msg.ex]` — so they must be promoted into the OSPF attribute tree from a model file that is not in the extracted library. **Their defaults and symbol maps are therefore UNVERIFIED**; only the fact that the model reads them, and that the version value is compared against `OspfC_Version_2`/`_3`, is verified |
| `Interface Information` | the per-interface table (§12.4); its help text says the defaults were taken from RFC 2328 |
| `Loopback Interfaces` | per-loopback `Name` and `Area ID` |

### 12.3 `Process Parameters` (per OSPF process)

| attribute | unit | default | symbols offered | read in |
|---|---|---|---|---|
| `Router ID` | — | **`Auto Assigned`** | — | `[v2.c]` 731 |
| `Start Time` | seconds | **`uniform (5.0, 10.0)`** | the whole `oms_dist` menu | `[v2.c]` 535 |
| `Administrative Weight (Intra-Area)` | — | **110** | 20, 90, 100, 110, 115, 120, 170, 220 | `[v2.c]` 747 |
| `Administrative Weight (Inter-Area)` | — | **110** | same | `[v2.c]` 748 |
| `Administrative Weight (External)` | — | **110** | same | `[v2.c]` 749 |
| `Administrative Weight (Prefix)` | — | `None` | per-prefix table (`IP Address`, `Wildcard`, `Administrative Weight` default 110) | not read in v2 paths (**UNVERIFIED** whether any code path reads it) |
| `Reference Bandwidth` | bit/s | **`100 Mbps`** (= 1e8) | `1000 Mbps`, `100 Mbps`, `10 Mbps` | `[v2.c]` 954 |
| `SPF Calculation Parameters.Style` | — | **`LSA Driven`** | `Periodic`, `LSA Driven` | `[v2.c]` 477 |
| `SPF Calculation Parameters.Delay` | seconds | **5** | — | `[v2.c]` 489 (LSA-driven only) |
| `SPF Calculation Parameters.Hold Time` | seconds | **10** | — | `[v2.c]` 493 (both styles) |
| `Area Information` | — | `Not Specified` | table (§12.5) | `[v2.c]` 518 |
| `Area Summarization` | — | `No Address Aggregation` | table: `Area ID`, `Address`, `Subnet Mask/Prefix Length`, `Status` | `[v2.c]` 522, 1584–1650 |
| `Virtual Links` | — | — | table: `Transit Area`, `Neighbor Router ID`, `Retransmission Interval`, `Hello Interval`, `Router Dead Interval` | `[v2.c]` 526, 1707–1770 |
| `Default Route Information.Status` | — | **`Do not Originate`** | `Do not Originate`, `Originate`, `Originate Always` | `[v2.c]` 589 |
| `Default Route Information.Metric` | — | **1** (symbol 20 offered) | — | `[v2.c]` 608 |
| `Default Route Information.Metric Type` | — | **`External Type 2`** | `External Type 1`, `External Type 2` | `[v2.c]` 611 |
| `Default Route Information.Route Map / Route Policy` | — | `Not Set` | — | — |
| `External Route Information` | — | `None` | table (§12.6) | `[v2.c]` 1253 |
| `Redistribution` | — | `Disabled` | `Disabled`, `Enabled`, edit | `[v2.c]` 992 |
| `Redistribution.Default Metric` | — | **`Not Configured`** (the `Enabled` shorthand means metric **20**) | `Not Configured`, 0, 20 | `[v2.c]` 997 |
| `Redistribution.Routing Protocols` | — | `None` / `All w/ Default Metric` | rows: Directly Connected, Static, IGRP, EIGRP, IS-IS, BGP, RIP, each default `Redistribute w/ Default`; per row `Redistribution`, `Process Tag`, `AS Number`, `Metric`, `Metric Type`, `Redistribution Type`, `Route Map / Route Policy` | `[v2.c]` 999–1210 |
| `Network Information` | — | `None` | table of `Network` entries | **GUI only** — its own help text states that the attribute does not affect simulation behaviour |

`Router ID` = `Auto Assigned` means OSPF takes IP's already-computed router id
(`ip_module_data.router_id`, which IP derives from the first loopback or the first IP interface
address). Anything else is parsed as a dotted-quad. **VERIFIED** `[v2.c]`.

`Start Time` is **drawn once per process at init** from the distribution string
(`oms_dist_load_from_string` + `oms_dist_outcome`), redrawn while the outcome is negative, and then
a process interrupt with code `OSPFC_START` (150) is scheduled at that time. A node that fails
before its start time and recovers afterwards re-schedules the start for `now`.
**VERIFIED** `[v2.c]` 535–545, `[proc.c]` 5138 and 5217–5222.

### 12.4 `Interface Information` row

**VERIFIED** `[attr]` and `[intf.c]` `ospf_interface_info_read`.

| attribute | unit | default | symbols | notes |
|---|---|---|---|---|
| `Name` | — | `N/A` | — | read-only; its help text says the value has no effect on the run |
| `Status` | — | `Disabled` | `Disabled`, `Enabled` | read-only, driven by IP's `Routing Protocol(s)` |
| `Silent Mode` | — | `Disabled` | `Disabled`, `Enabled` | → `passive_mode`; suppresses Hellos (§5.6) |
| `Type` | — | **`Point To Point`** | `Point To Point`, `Broadcast`, `Non-Broadcast`, `Point To Multipoint`, `MANET` | → `interface_type`; MANET on a v2 process is **silently rewritten to Point To Point** with a log (§16) |
| `Router Priority` | — | **1** | — | 0 ⇒ not DR-eligible |
| `Area ID` | — | **`0`** (0.0.0.0) | — | |
| `Process Tag(s)` | — | **`1`** | — | only the first tag is used if several are configured |
| `Cost` | — | **`Auto Calculate`** (= −1) | `Auto Calculate`, 1 | §9.10 |
| `TE Metric` | — | `IGP Metric` | — | traffic-engineering metric; not read on the v2 LSA path |
| `Timers.Interface Transmission Delay` | seconds | **1.0** | `Default`, `MANET Recommended` presets | ages LSAs on flooding/retransmission (§8.4) |
| `Timers.Hello Interval` | seconds | **10.0** | — | §5.7 |
| `Timers.Router Dead Interval` | seconds | **40.0** | — | §5.8, §6.8 |
| `Timers.Retransmission Interval` | seconds | **5.0** | — | §6.8, §6.11, §8.16 |
| `Neighbor List` | — | `None` | rows of `Neighbor Address`; **only that column is read** — the row's router priority is the literal **1** (`ospf_neighbor_create(addr, Start, 1, intf)`, **VERIFIED** `[nbr.ex]` 340-381) | only meaningful for `Non-Broadcast` and `Point To Multipoint`. Each row becomes a real neighbour **process**, invoked with `Start`, so it reaches `Attempt` and its inactivity timer runs |

When the row is **missing** from the table, the hard-coded fallbacks of §5.11 apply (they match
these defaults, except `Area ID` which becomes 0.0.0.0 and `Type` which becomes `Pt_To_Pt`), and a
configuration log entry is written **once per node** (`ospf_intf_table_attr_log_write`, guarded by
`intf_missing_rows_flag`). **VERIFIED** `[intf.c] [v2.c] [log.ex]`.

### 12.5 `Area Information` row

**VERIFIED** `[attr]` and `[v2.c]` 1515–1545.

| attribute | default | symbols | read? |
|---|---|---|---|
| `Area ID` | `Specify...` | — | yes |
| `Area Type` | **`Normal`** | `Normal`, `Stub Area`, `Totally Stub Area`, `Not-So-Stubby-Area (NSSA)`, `NSSA Totally Stub Area` | yes — but only the first three have enum values (§10.3) |
| `Default Route Information.Status` | **`Do Not Originate`** | `Do Not Originate`, `Originate` | the *area-level* status; not read on the v2 path (**UNVERIFIED**) |
| `Default Route Information.Metric` | **1** (symbol 20 offered) | — | yes → `area.default_cost` |
| `Default Route Information.Metric Type` | `External Type 2` | `External Type 1`, `External Type 2` | not read for the area default summary, which is a **type-3** LSA |
| `Redistribute into NSSA` | `Disabled` | `Disabled`, `Enabled` | **not read** |
| `Demand Circuit` | `Not Configured` | `Not Configured`, `Disabled`, `Enabled` | **not read** (§11.3) |
| `MPLS LDP Sync` | `Not Configured` | `Not Configured`, `Disabled`, `Enabled` | **not read** on the v2 path |

### 12.6 `External Route Information` row

**VERIFIED** `[attr]` and `[v2.c]` 1270–1275.

| attribute | default | notes |
|---|---|---|
| `Destination Address` | `Specify ...` | dotted quad |
| `Destination Mask` | `Specify ...` | symbols `Class A` = 255.0.0.0, `Class B` = 255.255.0.0, `Class C` = 255.255.255.0 |
| `Cost` | — | positive integer; meaning depends on `Metric Type` |
| `Metric Type` | **`Type 2`** | `Type 1`, `Type 2` |
| `Forwarding Address` | **`None`** (= 0.0.0.0) | 0.0.0.0 means "cost from the ASBR"; anything else means "cost from the forwarding address" (§10.6) |

---

## 13. Timers (summary card)

Every value below is **VERIFIED** at the cited site. `U(a,b)` is `op_dist_uniform` over `[a,b)`
drawn from the calling process's stream.

| timer | expiry | jitter | handler / event | source |
|---|---|---|---|---|
| first Hello after an interface leaves `Down` | `now + U(0, 0.1)` s | yes | `ospf_interface_hello_timer_set` | `[intf.c]` state 0 exit |
| Hello (steady state) | `now + HelloInterval + U(0, HelloInterval/10)` | yes | same | `[intf.c]` |
| Hello on a **virtual** interface | `now + HelloInterval` | **none** | `ospf_virtual_interface_hello_timer_set` | `[vintf.c]` |
| interface Wait timer | `now + RouterDeadInterval + U(0, 1.0)` | yes | **self** interrupt ⇒ `WAIT_TIMER` | `[intf.c]` |
| interface Wait timer (MANET) | `now + 10·HelloInterval + U(0, 1.0)` | yes | same | `[intf.c]` |
| neighbour inactivity | `now + RouterDeadInterval` | **none** | `ospf_neighbor_inactive_timer_expire` ⇒ `Inactive_Timer` | `[nbr.c] [nbr.ex]` |
| DD / LS-Request retransmission (`rxmt_timer`) | `now + U(0,1.0) + RetransmissionInterval` | yes | `ospf_neighbor_message_rxmt`, resends the stored copy | `[nbr.ex]` |
| LSA retransmission (`lsa_rxmt_timer`) | `now + U(0,1.0) + RetransmissionInterval` | yes | `ospf_neighbor_lsa_rxmt` | `[nbr.c] [nbr.ex]` |
| LSA retransmission, armed from the flood path | `now + RetransmissionInterval` | **none** | same | `[intf.ex]` `ospf_interface_flood` |
| delayed-ack timer | `now + U(0,1.0) + RetransmissionInterval/2` | yes | `ospf_lsa_ack_delay_timer_handler` | `[lsa.ex]` |
| delayed-ack timer (MANET) | `now + 1 + U(0,0.2)` | yes | same | `[lsa.ex]` |
| immediate-ack (MANET) | `now` | — | same | `[lsa.ex]` |
| lazy router-LSA origination, point-to-point | `now + 0.0` | — | `ospf_lsa_lazy_generate`, code 1 or 2 | `[intf.c] [nbr.c]` |
| lazy router-LSA origination, MANET | `now + 0.5` | — | same | `[intf.c] [nbr.c]` |
| MinLSInterval regeneration (router-LSA, network-LSA) | `installed_at + OSPFC_MIN_LS_INTERVAL` (5 s) | — | `ospf_area_router_links_lsa_regenerate` / `ospf_interface_network_links_lsa_regenerate` | `[area.ex] [intf.ex]` |
| slave keeps its last DD | `now + RouterDeadInterval` | — | `ospf_neighbor_dbase_sum_free` | `[proc.c]` |
| MaxAge purge after a neighbour reaches `Full` | `now + 0` | — | `ospf_neighbor_max_age_lsa_handle` | `[nbr.c]` |
| SPF, LSA-driven | `max(now + Delay, last_calc + HoldTime)` with a 1 ms slack | — | process interrupt, code 60 | `[lsa.ex]` |
| SPF, periodic | `now + HoldTime` | — | self interrupt, code 60 | `[proc.c]` |
| MANET flood jitter | `now + U(0, 0.1)` | yes | `ospf_interface_MANET_delayed_flood` | `[area.ex]` |
| OSPF process start | the `Start Time` outcome | from the distribution | process interrupt, code 150 | `[proc.c]` |

Architectural constants that are **not** timers in OPNET even though the RFC makes them so:
`OSPFC_LS_REFRESH_TIME` (1800 s) is never used (§8.4); `OSPFC_MAX_AGE` (3600) is only a marker;
`OSPFC_MIN_LS_ARRIVAL` (1 s) and `OSPFC_MAX_AGE_DIFF` (900 s) are comparison thresholds.

---

## 14. Statistics

Every name below is the exact string passed to `op_stat_reg` or `Oms_Dim_Stat_Reg`.
**VERIFIED** `[v2.c]` lines 680–684, 1945–2035 and 2780–2798, `[intf.ex]` 585–625 and 820–860,
`[nbr.ex]` 570–740, `[lsa.ex]`, `[intf.c]`, `[nbr.c]`.

**Convention**: every rate statistic is written as a **pair** — the value, then `0.0` at the same
simulated time — so that the collector integrates it as a rate. Our port must do the same (the
`ip` module already follows this convention). Also, the per-router and global traffic statistics
are written **only when `op_sim_time() > 0.0`**. **VERIFIED** `[nbr.ex] [intf.ex]`.

### 14.1 Module-local (the `ospf` module)

| name | unit | written when |
|---|---|---|
| `OSPF.Traffic Sent (bits/sec)` | bit/s | every OSPF packet sent (unicast and multicast paths) |
| `OSPF.Traffic Received (bits/sec)` | bit/s | every OSPF packet received by the root process |

### 14.2 Per OSPF process (local, dimensioned by process index)

Registered only while `process_index < op_stat_dim_size_get("OSPF Process.Traffic Sent (bits/sec)",
OPC_STAT_LOCAL, ...)` — the dimension size of the *sent* statistic alone gates all of them, even
though the dimension size of `"OSPF Process.Traffic Received (bits/sec)"` is queried on the line
before and then never used. **VERIFIED** `[v2.c]` lines 1947–1951.

Two different mechanisms, which our port must keep apart. **VERIFIED** `[v2.c]` lines 1952–2037:

- the first two rows below are plain `op_stat_reg(name, process_index, OPC_STAT_LOCAL)` followed by
  `op_stat_rename` to `"Traffic Sent (bits/sec) [Process (<tag>)]"` /
  `"Traffic Sent (pkts/sec) [Process (<tag>)]"` — note the renamed string drops the
  `OSPF Process.` prefix;
- every other row is `Oms_Dim_Stat_Reg(op_id_self(), "OSPF Process", "<name>", "[Process (<tag>)]",
  OPC_STAT_LOCAL)` plus `Oms_Dim_Stat_Annotate` with the same annotation. These are
  **annotated, not renamed**; how the (group, name, annotation) triple renders in a results file is
  §19.1.5's open question.

`OSPF Process.Traffic Received (bits/sec)` exists as a declared statistic — its dimension size is
queried — but it is **never registered and never written** anywhere in the OSPF sources. It is dead
and our port should not create it. **VERIFIED** by grep over `ospf/*.c`.

| name | unit |
|---|---|
| `OSPF Process.Traffic Sent (bits/sec)` | bit/s |
| `OSPF Process.Traffic Sent (pkts/sec)` | packet/s |
| `OSPF Process.Hello Traffic Sent (bits/sec)` | bit/s |
| `OSPF Process.Hello Traffic Sent (pkts/sec)` | packet/s |
| `OSPF Process.Database Description Traffic Sent (bits/sec)` | bit/s |
| `OSPF Process.Database Description Traffic Sent (pkts/sec)` | packet/s |
| `OSPF Process.Link State Request Traffic Sent (bits/sec)` | bit/s |
| `OSPF Process.Link State Request Traffic Sent (pkts/sec)` | packet/s |
| `OSPF Process.Link State Update (Multicast) Traffic Sent (bits/sec)` | bit/s |
| `OSPF Process.Link State Update (Multicast) Traffic Sent (pkts/sec)` | packet/s |
| `OSPF Process.Link State Update (Unicast) Traffic Sent (bits/sec)` | bit/s |
| `OSPF Process.Link State Update (Unicast) Traffic Sent (pkts/sec)` | packet/s |
| `OSPF Process.Link State Acknowledgement (Multicast) Traffic Sent (bits/sec)` | bit/s |
| `OSPF Process.Link State Acknowledgement (Multicast) Traffic Sent (pkts/sec)` | packet/s |
| `OSPF Process.Link State Acknowledgement (Unicast) Traffic Sent (bits/sec)` | bit/s |
| `OSPF Process.Link State Acknowledgement (Unicast) Traffic Sent (pkts/sec)` | packet/s |
| `OSPF Process.MANET Designated Router Status` | enum 0/1/2 (MDR-other / BMDR / MDR), MANET interfaces only |

"Unicast" is written from `ospf_neighbor_message_send`, "Multicast" from
`ospf_interface_message_adj_send`. **VERIFIED** `[nbr.ex] [intf.ex]`.

### 14.3 Global

| name | unit |
|---|---|
| `OSPF.Total OSPF Protocol Traffic Sent (bits/sec)` | bit/s |
| `OSPF.Total OSPF Protocol Traffic Sent (pkts/sec)` | packet/s |
| `OSPF Advanced.Hello Traffic Sent (bits/sec)` / `(pkts/sec)` | bit/s, packet/s |
| `OSPF Advanced.Database Description Traffic Sent (bits/sec)` / `(pkts/sec)` | bit/s, packet/s |
| `OSPF Advanced.Link State Request Traffic Sent (bits/sec)` / `(pkts/sec)` | bit/s, packet/s |
| `OSPF Advanced.Link State Update (Multicast) Traffic Sent (bits/sec)` / `(pkts/sec)` | bit/s, packet/s |
| `OSPF Advanced.Link State Update (Unicast) Traffic Sent (bits/sec)` / `(pkts/sec)` | bit/s, packet/s |
| `OSPF Advanced.Link State Acknowledgement (Multicast) Traffic Sent (bits/sec)` / `(pkts/sec)` | bit/s, packet/s |
| `OSPF Advanced.Link State Acknowledgement (Unicast) Traffic Sent (bits/sec)` / `(pkts/sec)` | bit/s, packet/s |
| `OSPF Advanced.Retransmission Traffic Sent (bits/sec)` / `(pkts/sec)` | bit/s, packet/s |

All registered **once per simulation**, guarded by a global init flag, from the root process.
**VERIFIED** `[v2.c]` 2780–2798.

Accumulators kept alongside them: `OspfI_Global_Bits_Accum`, `..._DD_Accum`, `..._LSR_Accum`,
`..._LSA_Accum`, `..._LSACK_Accum`, and per-router `OspfT_Router.bits_accum`. These are plain sums
of `op_pk_total_size_get`. **VERIFIED** `[nbr.ex]`.

### 14.4 Per-area global statistics (`OspfI_Max_Area_Stat` = 16 areas)

Registered with an annotation `"Area ID (<n>)"`. **VERIFIED** `[intf.c]` 1282–1330, `[nbr.c]` 205.

| name | unit | written when |
|---|---|---|
| `OSPF Advanced.LSA Origination Rate` | LSA/s | an LSA is put into a self-originated flood (`ospf_area_flood` with `self_orig`) |
| `OSPF Advanced.LSA Installation Rate` | LSA/s | `ospf_area_lsa_install` |
| `OSPF Advanced.LSA Acknowledgement Rate` | ack/s | a direct ack is sent, and once per delayed-ack packet |
| `OSPF Advanced.LSA Retransmission Rate` | LSA/s | each LSA added to a retransmitted LS Update |
| `OSPF MANET.Number of MDR Interfaces` | count | MANET only |
| `OSPF MANET.Number of Backup MDR Interfaces` | count | MANET only |
| `OSPF MANET.Number of Bidirectional Neighbors per Interface` | count | MANET only, at each Hello |
| `OSPF MANET.Number of Adjacent Neighbors per Interface` | count | MANET only, at each Hello |
| `OSPF MANET.MANET Neighbor Change Rate` | events/s | MANET only, on crossing the 2-Way boundary |
| `OSPF MANET.MANET Adjacency Change Rate` | events/s | MANET only, on entering/leaving `Full` |

### 14.5 Convergence statistics

Registered through the OMS convergence package under protocol `OmsC_Protocol_OSPF`.
**VERIFIED** `[v2.c]` (the init block).

| scope | name |
|---|---|
| local | `OSPF.Router Convergence Duration` |
| local | `OSPF.Router Convergence Activity` |
| global | `OSPF.Network Convergence Duration (sec)` |
| global | `OSPF.Network Convergence Activity` |

---

## 15. Log messages and traces

### 15.1 Notification-log handles

Created once by `ospf_notif_log_handles_init`, guarded by a function-static flag. All seven handles
use the category string `"OSPF"`. **VERIFIED** `[log.ex]` lines 44–140, read in full.

| category | subcategory | limit attribute |
|---|---|---|
| Protocol | `Protocol_Error` | `OSPF Protocol Log Message Limit` |
| Protocol | `Protocol_Warning` | same |
| Protocol | `LSDB_Export` | none — a hard-coded limit of **1000**, not an attribute |
| Configuration | `Model_Configuration_Error` | `OSPF Configuration Log Message Limit` |
| Configuration | `Model_Configuration_Warning` | same |
| Low-level | `KP_Invocation_Error` | nominally `OSPF Low-Level Log Message Limit`, but §12.1's copy-paste bug makes it the **configuration** limit's value |
| Results | `Unexpected_Results` | nominally `OSPF Results Log Message Limit`, same bug |

### 15.2 Log entries

The function names are the stable identifiers; the paraphrases below describe what each entry says,
in our own words. **VERIFIED** `[log.h] [log.ex]`.

| function | written when | content, in our words |
|---|---|---|
| `ospfnl_pttopt_rtrlinks_adv_missing(adv_rtr_id, adv_rtr_intf_addr, missing_vertex_rtr_id)` | the Dijkstra graph wants a router-LSA that is not in the database, for a point-to-point/multipoint link | the topology database is missing a router-LSA; names the advertising router, its interface address and the router whose LSA is missing; says routes will be absent and suggests the data-link technology (ATM, Frame Relay) is misconfigured |
| `ospfnl_netlinks_adv_missing(adv_rtr_id, adv_rtr_intf_addr, missing_vertex_rtr_intf_addr)` | the same for a missing network-LSA of a transit network | as above, for the transit network |
| `ospfnl_sim_eff_enabled()` | at init when simulation efficiency is on | explains that Hellos and timers stop after the stop time and how to turn it off |
| `ospfnl_sim_terminate()` | a fatal model error | says the OSPF model detected an error and points the reader at the simulation log |
| `ospf_router_id_invalid_log_write()` | no router id could be assigned | no router id for this node; its interfaces are ignored |
| `ospfnl_intf_area_id_invalid_log_write(intf_name)` | an interface's `Area ID` cannot be parsed | names the interface |
| `ospfnl_summary_area_id_invalid_log_write(area_id_str)` | an `Area Summarization` row names an unknown area | names the area id |
| `ospfnl_pkt_header_mismatch(rcv_intf_addr, src_addr)` | `ospf_rcvd_pkt_header_check` rejects a packet | names the receiving interface address and the sender |
| `ospfnl_virtual_link_config_error(err_msg, link_num)` | a virtual-link row is inconsistent | names the row number and the inconsistency |
| `ospfnl_interface_num_mismatch(ospf_intf_num, ip_intf_num)` | the OSPF and IP interface indices disagree | both numbers |
| `ospfnl_loopback_intf_area_not_found(loopback_addr, area_id)` | a loopback names an area that does not exist | both strings |
| `ospfnl_router_not_running_ospf()` | the node has no physical interfaces running OSPF | that sentence |
| `ospf_lsdb_export_log_write(contents)` | the LSDB export runs | the whole database text (§9.11) |
| `ospf_intf_table_attr_log_write()` | the `Interface Information` table has fewer rows than IP has interfaces | explains the row-count mismatch; written **at most once per node** |
| `ospf_subintf_table_attr_log_write(intf_name)` | the same for a `Subinterface Information` table | names the parent interface; at most once per node |
| `ospfnl_cspf_multiple_areas_log_write()` | CSPF is enabled on a router with more than one area | CSPF supports only one area |
| `ospf_manet_with_v2_log_write(router_id_str, interface_name_str)` | an interface of type `MANET` is configured under a **v2** process | names the router and interface; the type is silently changed to point-to-point |

### 15.3 Simulation errors (not log entries)

The reference model raises these through `ospf_warn_error` / `ospf_fatal_error` `[err.ex]`. Its own
sentences are its expression, not its interface, so they are not reproduced here or in the code
(sim/CONTRACT.md); what is reproduced is **when** each one fires and whether it aborts. The
reference wording stays in the untracked `docs/opnet-study` notes.

- **Abort**, on: an `OSPF Parameters` attribute that does not hold exactly one row (`[v2.c]`);
  an attempt to create an LSA of an unknown or unsupported type, with the type number
  (`ospf_lsa_create`, `[lsa.ex]`); an attempt to add an LSA to a message that is not an LS Update
  (`[msg.ex]`); a Database Description that lists an LSA type outside 1–5 (`[proc.c]`); and, on
  MANET, a Hello count past 2HopRefresh. **VERIFIED** `[v2.c] [lsa.ex] [msg.ex] [proc.c]`.
- **Recoverable**: an unnumbered IP interface whose OSPF type is not point-to-point.
  **VERIFIED** `[intf.c]`.

Our port's own texts live in `msg::` (`log.cpp`); `op_sim_error` carries `msg::unknown_lsa_type_in_dd()`
and `msg::too_many_parameters()`.

### 15.4 Trace tags

The full set of `op_prg_odb_ltrace_active` tags in the OSPF sources. **VERIFIED** by grep over
`ospf/*.c`.

`ospf`, `ospf_area_config`, `ospf_area_summary`, `ospf_event`, `ospf_flood`, `ospf_flush`,
`ospf_incremental_update`, `ospf_interface_detailed`, `ospf_interface_MDR`,
`ospf_interface_summary`, `ospf_lsa`, `ospf_lsa_rxmt`, `ospf_ls_database`,
`ospf_manet_hello_send`, `ospf_message`, `ospf_message_dbase_desc`, `ospf_message_hello`,
`ospf_message_ls_ack`, `ospf_message_ls_request`, `ospf_message_ls_update`, `ospf_message_send`,
`ospf_neighbor_summary`, `ospf_ot`, `ospf_rte_table`, `ospf_start`, `ospf_state`, `ospf_summary`,
`ospf_v3`, `ospf_version`, `ospf_warning`, plus the shared tags `cspf`, `cspf_djk`, `ip_redist`,
`per_prefix_distance`, `rk_debug`, `rte_policy`, `trace_inter_area`, `trace_rte_entry` and the
MANET-only `ospf_adjacency`. That is the complete set produced by
`grep -oh 'op_prg_odb_ltrace_active *("[^"]*"' ospf/*.c | sort -u` — 39 tags, of which
`ospf_interface_MDR` and `ospf_manet_hello_send` are MANET-only.

**The tag is the interface; the sentence is not.** The reference model's trace and warning
sentences are its own expression and are therefore neither quoted here nor reproduced in the code
(sim/CONTRACT.md); the table below says, in our words, what each line reports, and names the
`msg::` function that writes our wording. A test asserts the tag, the writer name and the
recorded count — never the prose.

| tag | what the line reports | our writer |
|---|---|---|
| `ospf_state` | an interface's operational state moved from one state to another — `[intf.c]`, inside the trigger condition (§5.10) | `msg::interface_state_change` |
| `ospf_state` | a neighbour's state moved, and which event drove it — `[nbr.c]`, unconditional | `msg::neighbor_state_change` |
| `ospf_lsa` | an advertisement arrived: its sequence number, type, receiving interface, sending neighbour and originating router — `[lsa.ex]` | `msg::lsa_received` |
| `ospf_lsa` | an advertisement this router originated came back on an interface — `[lsa.ex]` | `msg::self_originated_received` |
| `ospf_lsa` | the DR builds a network-LSA for a segment, with its sequence number; or the installation was suppressed — `[intf.ex]` | `msg::network_lsa_originated`, `msg::network_lsa_suppressed` |
| `ospf_flush` | an advertisement is being withdrawn from an area — `[lsa.ex]` | `msg::lsa_flushed` |
| `ospf_flood` | an advertisement left an interface of a router — `[area.ex]`. Note the tag is `ospf_flood`, **not** `ospf_flush`, and that in the reference the `sprintf` sits inside the per-LSA loop while the print sits after it, so only the **last** LSA of each packet is actually traced | `msg::lsa_flooded` |
| `ospf_event` | an interface was invoked with an event while in a state — `[intf.ex]`, written by `ospf_interface_invoke` before dispatch (§5.13) | `msg::interface_event` |
| `ospf_event` | a neighbour was invoked with an event while in a state — `[nbr.ex]`, written by `ospf_neighbor_invoke` before dispatch (§6.22) | `msg::neighbor_event` |
| `ospf_lsa_rxmt` | a node resent an advertisement to a neighbour over an interface — `[nbr.ex]` | `msg::lsa_retransmitted` |
| `ospf_message_ls_ack` | a neighbour acknowledged an advertisement, naming its originator — `[proc.c]` | `msg::lsa_acknowledged` |
| `ospf_message_send` | a message of a given type was unicast to a neighbour over an interface — `[nbr.ex]` | `msg::unicast_message_sent` |
| `ospf_rte_table` | a router recomputes the shortest-path tree of one area — `[rte.ex]` | `msg::spf_calculation` |
| `ospf_start` | OSPF begins operating on the node, and at which start time — `[proc.c]` | `msg::ospf_starting`, `msg::start_time_set` |
| `ospf_message` | an OSPF packet arrived before this node started OSPF and was discarded — `[proc.c]` and the root-process equivalent in `[v2.c]` | `msg::not_yet_active` |

The warning entries `ospf_warn_error` produces, which are observable through the Protocol log
(**VERIFIED** `[proc.c] [lsa.ex]`), report:

| writer name | what it reports | our writer |
|---|---|---|
| `hello_inconsistent_header` | a Hello whose header does not match the receiving interface; dropped | `msg::hello_inconsistent_header` |
| `hello_inconsistent_mask` | a Hello whose network mask differs from the interface's, with both values | `msg::hello_inconsistent_mask` |
| `hello_inconsistent_address` | a Hello whose source address is not on the interface's network, with both values | `msg::hello_inconsistent_address` |
| `hello_inconsistent_hello_interval` | a Hello whose hello interval differs, with both values | `msg::hello_inconsistent_hello_interval` |
| `hello_inconsistent_dead_interval` | a Hello whose dead interval differs, with both values | `msg::hello_inconsistent_dead_interval` |
| `hello_inconsistent_ext_capability` | a Hello whose E bit disagrees with the area's external-routing setting | `msg::hello_inconsistent_ext_capability` |
| `hello_lls` | a Hello with the L bit on a non-MANET interface, or without it on a MANET interface; dropped | `msg::hello_lls_on_non_manet`, `msg::hello_lls_missing_on_manet` |
| `dd_inconsistent_header` | a Database Description whose header does not match the receiving interface; dropped | `msg::dd_inconsistent_header` |
| `dd_neighbor_not_found` | a Database Description for which no neighbour of the interface could be found | `msg::dd_neighbor_not_found` |
| `lsr_inconsistent_header` / `lsu_inconsistent_header` / `lsack_inconsistent_header` | the same header mismatch for LS Request, LS Update and LS Acknowledgement. The reference spells the acknowledgement message's own word with the American "-gment" and every statistic name with "-gement"; only the **statistic** spelling is an interface and it is reproduced exactly (§14) | `msg::lsr_inconsistent_header`, `msg::lsu_inconsistent_header`, `msg::lsack_inconsistent_header` |
| `invalid_state_event` | the dispatch tables' `undef_handler` cells: an event with no meaning in the current interface or neighbour state (§5.13, §6.22) | `msg::invalid_interface_state_event`, `msg::invalid_neighbor_state_event` |
| `invalid_lsa_type` | an advertisement whose type is outside the five OSPFv2 types, skipped (§8.12) | `msg::invalid_lsa_type` |
| `lsa_older_than_database` | an arriving advertisement staler than the database instance, with its sequence number and the receiving interface | `msg::lsa_older_than_database` |
| `self_orig_unknown_type` | a self-originated advertisement of a type the model does not know (§8.13) | `msg::self_orig_unknown_type` |
| — | the reference also warns about adding an LSA of unknown type to a message, and about sizing an LSA of undetermined type; both are unreachable here because `lsa.hpp` has no untyped LSA | — |

---

## 16. Deliberate simplifications versus RFC 2328

Each item is a behaviour we must reproduce, not a bug to fix (items 30 and the log-limit note in
§12.1 are the exceptions, and say so). All **VERIFIED** at the cited section.

1. **LSAs do not age with time.** No refresh timer, no per-second ageing; `age` counts hops ×
   `TransmitDelay` only. `OSPFC_LS_REFRESH_TIME` is defined and never referenced. A stale LSA is
   removed only by an explicit flush or by a MaxAge LSA arriving. §8.4
2. **One global LSA sequence counter** shared by the whole simulation, starting at 0, instead of
   per-LSA `InitialSequenceNumber` 0x80000001 with wrap handling. §8.3
3. **No LS checksum.** The field exists only to be echoed in an LS Ack; `ospf_lsa_compare` ignores
   it, so RFC 2328 §13.1's checksum tie-break is absent. §8.5, §8.6
4. **No authentication of any kind** — no AuType, no authentication field data, no configuration,
   no failure path. §11.1
5. **No NSSA and no type-7 LSA**, although the GUI offers both NSSA area types. §10.3
6. **No graceful restart / NSF, no demand circuits, no DoNotAge.** §11.2, §11.3
7. **No TOS-specific metrics anywhere.** Router-LSA links are a flat 12 bytes, summary LSAs a flat
   8, AS-external LSAs a flat 16, and the comments say TOS is not modelled. §7.5, §8.9, §8.10
8. **No external route tag.** The field index exists; the data structure and the code do not. §8.10
9. **No interface-MTU field in the DD packet and therefore no MTU-mismatch check.** The 64 bits are
   accounted for but carry nothing. §7.3
10. **The Loopback interface state and the `Loop_Ind` / `Unloop_Ind` events are not modelled**,
    though the enumerants exist. §5.1
11. **`Attempt` has no timeout of its own**; only the inactivity timer takes a neighbour out of
    `Attempt`. NBMA polling (`PollInterval`) does not exist; instead the DR election invokes
    `Start` on every priority-0 neighbour of a `Non_Broadcast` interface. §5.9, §6.4
12. **`Seq_Num_Mismatch` and `Bad_Ls_Req` are the same predicate** (`ADJ_RESET`) in every state.
    §6.2
13. **MANET on a v2 process is silently rewritten to point-to-point** with a log entry. §12.4
14. **Only "Originate Always" works** for default-route origination; "Originate" is a documented
    no-op. §10.7
15. **The `Network Information` attribute has no effect**; OSPF interfaces come from IP's
    per-interface `Routing Protocol(s)` bits instead. §12.3
16. **MPLS can only trigger SPF on process index 0**, and `"routing information"` (unqualified) and
    the CSPF graph are published for process 0 only. §3, §1.2
17. **Jitter where the RFC has none.** Hello = `HelloInterval + U(0, HelloInterval/10)` (mean
    `1.05×`), Wait = `RouterDeadInterval + U(0,1)`, both retransmission timers
    `+U(0,1)`, the delayed-ack timer `RetransmissionInterval/2 + U(0,1)`. The inactivity timer and
    the virtual-link Hello timer have **no** jitter. §13
18. **The MTU fit test can overshoot by one LSA.** The test is
    `size(pk) > mtu*8 - size(next LSA)` *after* the current LSA has already been added. §6.11,
    §8.15
19. **Router-LSA origination is deferred by a zero-delay interrupt on point-to-point interfaces**
    and immediate on every other type, which changes the number of LSAs produced by a burst of
    adjacency changes. §5.10, §6.10
20. **An LS-Request entry is billed at 96 bits while the whole 160-bit header travels**, and an
    LS-Ack's "header size" for MTU arithmetic is 184 bits where the LS-Request's is 192. §7.1
21. **A `Backup` interface that receives an LSA from a router that is neither DR nor BDR sends no
    acknowledgement at all.** §8.15
22. **The whole remainder of an LS Update is discarded** when one of its LSAs is still on the
    neighbour's LS-request list (`Bad_Ls_Req`). §8.12
23. **An LSA that arrives within `MinLSArrival` of the installed instance is dropped silently** —
    no acknowledgement either. §8.12
24. **Only networks, ABRs and ASBRs become routing-table entries**; there are no host routes to
    ordinary routers. §9.8
25. **SPF is always a full recomputation per area**; only the push into IP and the single-LSA
    summary/external passes are incremental. §9.7
26. **Inter-area routes are read from the backbone's summaries only** (for an ABR), or from the one
    active area's (otherwise). An ABR not attached to the backbone computes no inter-area routes.
    §10.5
27. **Loopback cost is 1, or 0 when IP's vendor string is exactly `"Juniper Networks"`.** §9.10
28. **The SPF hold-time comparison carries a hard-coded 1 ms slack.** §9.6
29. **Building the Dijkstra graph consumes global LSA sequence numbers** through the synthetic
    stub-network LSAs. §9.3
30. **`ospf_notif_log_handles_init` reads the results and low-level log limits under the
    configuration limit's name.** §12.1 — this one is a plain bug; our port should read the right
    names and say so.
31. **Both FSMs sit behind a state/event dispatch table**, so an event's effect depends on the
    *current state* before the FSM is ever entered: a Hello above `Attempt` only resets a timer, an
    `Adj_OK` that keeps the adjacency is swallowed, a duplicate teardown in `Down` is a no-op, and
    an undefined pair costs one warning rather than an abort. §5.13, §6.22
32. **`Nbr_Change` reaches the interface FSM as a zero-delay process interrupt** from `DR_Other`,
    `Backup` and `DR` (and is suppressed in `Waiting` and on point-to-point interfaces), so the DR
    election runs in a later event at the same simulated time, once per queued interrupt. §5.13
33. **Simulation efficiency is on by default in the model's own fall-back**, with a 260 s stop
    time, and is forced off only when MPLS LSPs exist. §12.1, §11.4
34. **Only types 1 and 2 are re-originated when a self-originated LSA comes back newer**; types 3,
    4 and 5 produce a warning and nothing else. §8.13

---

## 17. How this plugs into the existing NetLab modules

### 17.1 Module layout

A new module `sim/modules/ospf/` producing library `netlab_ospf`, namespace `netlab::ospf`, tests
`netlab_ospf_tests`. It depends on the public headers of `core`, `kernel`, `rng`, `results`,
`packet`, `process`, `netaddr`, `netmodel` and `ip` only — never on their internals (contract
§Layout). The behaviour contract is this file; the code description belongs in a new
`sim/docs/ospf.md`.

### 17.2 Process models to register (`netlab::process`)

Four FSM tables, matching §3–§6 one for one, plus the virtual-interface one:

| model name | class | states | kind of states | spec |
|---|---|---|---|---|
| `ospf_v2` | `OspfRoot` | 3 | all unforced | §3 |
| `ospf_process` | `OspfProcess` | 2 | all unforced | §4 |
| `ospf_interface_v2` | `OspfInterface` | 8 | `Calc DR` and `Init` forced | §5 |
| `ospf_neighbor_v2` | `OspfNeighbor` | 10 | `DetAdj` and `Init` forced | §6 |
| `ospf_virtual_interface_v2` | `OspfVirtualInterface` | 3 | `Init` forced | §10.8 |

`sim/docs/process.md` §"Forced state" and the 1,000,000-step forced-loop bound already give exactly
the semantics these tables need: `Calc DR` and `DetAdj` are forced states whose outgoing conditions
are evaluated immediately after their enter executives, which is how OPNET expresses "decide and
move on". One caution from `process.md`: our engine treats "no true condition and no default" as an
FSM error, while OPNET silently stays put. Both `ospf_v2`'s `Idle` and `ospf_neighbor_v2`'s states
rely on that silence (e.g. a second `OSPFC_START` in `Idle`, §4; a `Hello_Rcvd` in `Full`, §6.4), so
**every state of all five models needs an explicit self-arc default transition** that does nothing.
Without it our engine will fail runs that OPNET completes.

### 17.3 Node layout and wiring

The protocol lives in its own processor module of the node, exactly as `sim/docs/ip.md` §"What the
wave-4 routing protocols use" describes:

1. the module registers one process in the process registry under `protocol = "ospf"`, so that
   `ip_dispatch` can find it and `ip_encap` can map a stream to it;
2. the single input stream from IP is index 0 (`OSPF_INSTRM`, §1.3); the output stream index to IP
   is discovered at init from the stream's `src stream` attribute and cached in
   `OspfT_Router.ip_outstrm`;
3. `ip_dispatch` wakes the module with a **remote interrupt, code 0** ("operate") or **code 1**
   ("the table will be imported, stall"). Code 0 maps to `IP_NOTIFICATION` and code 1 to
   `IMPORT_TABLE` in §3's table — note that our `ip` module's code 1 and OPNET's
   `IP_IMPORT_TABLE` serve the same purpose, so the root FSM's two arcs out of `Init` are wired to
   those two codes;
4. `RouteApi::attach(node)` gives the interface table and the route installation; routes are
   installed with `install(RouteSpec)` carrying `proto = ospf`, `source_id =` the OSPF process
   index (so two OSPF processes in one node do not take each other's routes, which is exactly what
   §1.2's per-tag `IpT_Rte_Info` does), `distance =` `admin_intra_area` / `admin_inter_area` /
   `admin_external` by path type, and one `RouteSpec` next hop per equal-cost path (§9.8);
5. `set_install_hook(ospf, source_id, hook)` replaces OPNET's `inet_install_proc`
   (`ospf_route_install`, §1.2);
6. `set_redistribution_sink(...)` replaces the `IPC_EXT_RTE_REMOTE_INTRPT_CODE` redistribution
   interrupt of §4 and §10.7; the "cache redistributions that arrive before `Start Time`" rule of
   §4 must be implemented on top of it, because our sink fires immediately;
7. `subscribe_events(module)` with the observer codes −9001…−9004 replaces
   `OPC_INTRPT_FAIL`/`OPC_INTRPT_RECOVER` for per-interface link state; the node-level fail/recover
   interrupts stay as they are (§3, §4, §11.2);
8. Hellos, LS Updates and LS Acks are sent by setting `out_intf_index` in the `ip_encap_req_v4` ICI
   — which is what `sim/docs/ip.md` describes as the "leave by one named interface" path — in place
   of OPNET's `inet_encap_req` with `multicast_major_port` (§6.14, §8.15). Unicast DD and
   LS-Request packets set `out_intf_index` and the neighbour's address as the destination.

### 17.4 Determinism obligations

`sim/CONTRACT.md` forbids anything that makes results depend on thread count or container hashing.
Three OSPF-specific hazards:

1. **The global LSA sequence counter** (§8.3) is a single mutable integer touched by every router.
   In a partitioned run it must not be shared. Our port keeps it **per `OspfT_Router`** and makes
   the initial value a function of `(node objid, process index)` so that it is reproducible, then
   records the deviation in `sim/docs/ospf.md`. A run that must match an OPNET capture LSA-number
   for LSA-number can instead be run single-partition with a truly global counter behind the kernel's
   ordered-event guarantee; that is a test-only mode.
2. **Every list walk must stay in insertion order** — the DR election (§5.9), the Hello neighbour
   list (§7.2), the network-LSA attached-router list (§8.8), `dbase_summary_list` (§6.6), the
   flood lists (§8.15) and the Dijkstra vertex vector (§9.8) are all order-sensitive and all are
   plain singly linked lists in OPNET. No `unordered_*` may appear in any of them.
3. **Randomness** only through the calling process's own stream (`op_dist_uniform`), at exactly the
   points §13 lists and in exactly that order; a single extra or missing draw desynchronises every
   later timer in that process.

### 17.5 `op_*` KPs the `process` module does not have yet

From `sim/docs/process-kp-coverage.md`. "Blocking" means OSPF cannot be written without it.

| KP | current status | why OSPF needs it |
|---|---|---|
| `op_pk_nfd_size_set` | **unimplemented** ("field widths are fixed by the format") | **blocking.** Every OSPF packet overrides a structure field's width at runtime: `LSA_header_list` → `n*96` (LS Request), `n*160` (DD, LS Ack), `LSA_list` → the running LSA total, and the v3 `header info`/`fields` resizes. Without it no OSPF packet has the right size and every MTU-fit test is wrong. §6.7, §7, §8.15, §8.16 |
| `op_stat_dim_size_get` | unimplemented | **blocking** for the per-process statistics: OPNET registers them only while `process_index < dim_size` (§14.2) |
| `op_stat_rename` | unimplemented | needed for the `"<base> [Process (<tag>)]"` names of §14.2 |
| `op_prg_pmo_define`, `op_prg_pmo_alloc` | unimplemented | OSPF pool-allocates LSA headers, LSA bodies, router-link entries, invoke-info structures and the MANET TLVs. A C++ port can use ordinary allocation, but then the KP names stay unimplemented and that must be stated in the coverage note rather than silently skipped |
| `op_prg_cmo_define`, `op_prg_cmo_alloc`, `op_prg_cmo_dealloc` | unimplemented | MANET interface internals only (§19) |
| `op_prg_odb_ltrace_active` | adapted — **always false** | every trace line of §15.4 is therefore dead in our engine. Since the acceptance tests in §18 match on trace text, the module needs a real trace predicate (an `ospf` trace-tag set on the network) or the tests must read the equivalent facts from statistics instead |
| `op_ev_state`, `op_ev_ici`, `op_ev_src_id` | unimplemented | not needed by OSPF (checked: no call sites in `ospf/*.c`) |

KPs OSPF needs that **are** already available, so no work is required: `op_pro_create`,
`op_pro_invoke`, `op_pro_invoker` (direct/indirect, which is the whole of §1.1),
`op_pro_argmem_access`, `op_pro_parmem_access`, `op_pro_modmem_install/access`, `op_pro_tag_set`,
`op_intrpt_schedule_self/process/call/remote`, `op_intrpt_type/code/ici`, `op_ev_valid/pending/
cancel/cancel_if_pending`, `op_pk_create_fmt`, `op_pk_nfd_set/get/access`, `op_pk_fd_set/get/
access_ptr`, `op_pk_copy`, `op_pk_total_size_get`, `op_pk_send_forced`, `op_ici_create/install/
attr_set*/attr_get*`, `op_stat_reg/write/valid`, `op_ima_obj_attr_get*`, `op_ima_sim_attr_get/
exists`, `op_prg_list_*`, `op_prg_mem_alloc/free`, `op_prg_log_handle_create`,
`op_prg_log_entry_write`, `op_dist_uniform`, `op_dist_load_from_string`, `op_dist_outcome`,
`op_topo_parent/child/child_count`, `op_id_self`, `op_sim_time`, `op_sim_error`, `op_sim_end`.

### 17.6 Non-`op_*` support packages the module needs

These are OPNET *packages*, not kernel procedures, so they are outside
`process-kp-coverage.md` and must be provided by the `ospf` module itself or by a shared one:

| package | OPNET names | what to do in our port |
|---|---|---|
| directed graph | `prg_graph_create/destroy`, `prg_graph_edge_insert`, `prg_graph_edge_exists`, `prg_graph_vertex_all_get`, `prg_graph_edge_all_get`, `prg_vertex_client_state_get/set`, `prg_edge_client_state_get/set`, `prg_graph_client_state_set` | a small deterministic graph type inside `netlab::ospf` (vertices and edges in insertion order, client-state slots keyed by an integer) |
| Dijkstra | `prg_djk_graph_init`, `prg_djk_edge_weight_set`, `prg_djk_consider_proc_register`, `prg_djk_graph_cache_enable`, `prg_djk_single_source_compute`, `prg_djk_next_hops_get`, `prg_djk_path_cost_get`, `prg_djk_path_get_options` | our own Dijkstra with (a) a *consider* hook (§9.5), (b) a **vector of equal-cost first-hop edges** per destination, (c) a deterministic tie-break — see §19 |
| binary hash table | `prg_bin_hash_table_create/destroy`, the (type, router-id) key | a flat map ordered by key; the hash is only an index, it must not reach a result |
| vector | `prg_vector_create/size/access/destroy` | `std::vector` |
| prefix tree | `oms_ptree_*` | reuse `netaddr::Ipv4PrefixTable`, which `ip`'s `Fib` already uses |
| process registry | `oms_pr_process_register/discover`, `oms_pr_attr_set/get` | the `op_pro_registry_*` adaptations already in the KP layer |
| dimensioned statistics | `Oms_Dim_Stat_Reg/Write/Annotate/Handle_Is_Valid` | a thin wrapper over `op_stat_reg` + `op_stat_write` that takes (group, name, annotation, scope); needed by most of §14 |
| convergence statistics | `OmsC_Protocol_OSPF` and the convergence handles | the four names in §14.5 |
| distributions by string | `oms_dist_load_from_string`, `oms_dist_outcome` | already `op_dist_load_from_string` / `op_dist_outcome` |
| IP multicast group membership | `Ip_Address_Multicast_Register/Deregister` | **missing from `ip`**: `sim/docs/ip.md` lists multicast as a known gap and drops multicast datagrams with "Routing Blackhole". OSPF cannot receive `224.0.0.5`/`224.0.0.6` without it. The minimum addition is a per-interface set of accepted group addresses consulted by the local-delivery test, which is far less than full multicast routing |
| IP interface metrics | `ip_rte_intf_user_metrics_get` (`bandwidth` in kbit/s, `delay` in units of 10 µs), `inet_rte_intf_mtu_get`, `ip_rte_intf_unnumbered`, `ip_rte_intf_is_unconnected`, `ip_rte_intf_conn_link_objid_get`, `ip_rte_intf_addr_get`, `inet_rte_v4intf_mask_get`, the secondary-address list, the loopback list, and `ip_module_data.router_id` and `.vendor_name` | all of these must be reachable through `RouteApi::interfaces()`; `bandwidth` and `delay` drive the auto cost (§9.10), `mtu` drives every packet-fitting rule, `vendor_name` drives the loopback cost |
| MPLS / TE | `mpls_lsp_exists`, `mpls_path_list_for_lsps_exists`, `ip_te_significant_change_notify_register/deregister`, `cspf_djk_graphs_build`, `cspf_rte_compute` | out of scope for wave 4; the hooks are stubbed and the `SIG_CHANGE` arc of §6.4 is never taken |

### 17.7 Where this sits relative to the other specs

- `sim/docs/spec-ip-routing-core.md` already describes the route-installation interface; this spec
  consumes it and adds nothing to it except the multicast-membership requirement above.
- `sim/docs/netmodel.md` supplies the link bandwidths that feed the auto cost, and the
  failure/recovery events that feed §3 and §11.2.
- `sim/docs/packet.md` supplies the structure-field packets of §7; the one capability it must grow
  is a runtime field-size override (`op_pk_nfd_size_set`, §17.5).
- `sim/docs/results.md` supplies the statistic sinks for §14, including the "value then 0.0" rate
  convention the `ip` module already follows.

---

## 18. Acceptance tests

Each test states the expected number, not a direction. Numbers derived purely from the sources are
marked **[derived]**; numbers that would need a real OPNET run to confirm are marked
**[needs capture]** and belong to the validate module's reference-capture work, not to the unit
tests.

### Packet and LSA sizing

1. **Hello, no neighbours.** Build a Hello on an interface with any configuration. Expected total
   size **352 bits (44 bytes)** = 8 (`type`) + 160 (`fields`) + 184 (`header info`). **[derived,
   §7.2]**
2. **Hello, three listed neighbours.** Three neighbours in state `Init` or higher ⇒
   **352 + 3·32 = 448 bits (56 bytes)**; a fourth neighbour in `Down` or `Attempt` must not change
   that number. **[derived, §7.2]**
3. **LS Request, 7 entries.** Expected **192 + 7·96 = 864 bits (108 bytes)**, where 192 =
   `ospf_message_lsr_header_size(v2)` and `fields` contributes 0. **[derived, §7.4]**
4. **LS Ack, 5 headers.** Expected **184 + 5·160 = 984 bits** for the model's own MTU accounting,
   and **192 + 5·160 = 992 bits (124 bytes)** as the packet's total size (the 8-bit `type` is
   excluded from `ospf_message_lsack_header_size` but present in the packet). Both numbers must
   appear in the implementation, used in the two different places. **[derived, §7.1, §7.6]**
5. **LS Update carrying one router-LSA with 3 links.** LSA body `4 + 3·12 = 40` bytes, plus the
   20-byte header ⇒ **60 bytes = 480 bits**; packet total
   **8 + 32 + 184 + 480 = 704 bits (88 bytes)**. **[derived, §7.5, §8.7]**
6. **LS Update carrying one network-LSA with 4 attached routers.** LSA = `4 + 4·4 + 20 = 40`
   bytes; packet total **8 + 32 + 184 + 320 = 544 bits (68 bytes)**. **[derived, §7.5, §8.8]**
7. **Summary and external LSA sizes.** A type-3 or type-4 LSA is always **28 bytes**; a type-5 LSA
   is always **36 bytes**, independent of mask length, forwarding address or metric type.
   **[derived, §7.5]**
8. **LS-Request fill on a 1500-byte MTU.** `max_lsr_headers = (1500·8 − 192)/96 = 11808/96 = **123**`.
   With 200 entries on the request list, the first LS Request must carry exactly 123 entries and
   `pending_req` must hold exactly 123. **[derived, §6.7]**
9. **LS-Ack batching on a 1500-byte MTU.** `max_lsack_headers = (12000 − 184)/160 = **73**`. With
   150 delayed acks queued, the timer handler must send exactly **3** packets, carrying 73, 73 and
   4 headers in that order. **[derived, §8.16]**
10. **DD header batching on a 1500-byte MTU.** When the master still has summaries to send and they
    do not all fit, `last_dd_lsa_header_index = (12000 − 256)/160 = **73**` and the M bit is set;
    when they do all fit, the index is the list size and the M bit is clear. **[derived, §6.18]**

### Interface cost

11. **Auto cost table**, with `Reference Bandwidth` = 100 Mbps: bandwidth 10 Mbit/s → cost **10**;
    100 Mbit/s → **1**; 1 Gbit/s → **1** (floor is 0, clamped up); 1.544 Mbit/s → **64**;
    64 kbit/s → **1562**; 56 kbit/s → **1785**. **[derived, §9.10]**
12. **Auto cost clamp.** `Reference Bandwidth` = 1000 Mbps on a 9.6 kbit/s link gives
    `floor(1e9/9600) = 104166`, clamped to **65535**. An explicitly configured `Cost` of 100000 is
    **not** clamped and stays 100000. **[derived, §5.11]**
13. **Loopback cost.** Default vendor ⇒ the loopback stub link in the router-LSA has cost **1**;
    with IP's `vendor_name` set to exactly `"Juniper Networks"` ⇒ cost **0**. **[derived, §8.7]**

### DR/BDR election

14. **Three-router broadcast segment, priorities 1/1/1, router IDs 1.1.1.1, 2.2.2.2, 3.3.3.3, all
    in 2-Way.** After the wait timer fires on all three, DR = **3.3.3.3**, BDR = **2.2.2.2**,
    and 1.1.1.1 ends in FSM state `DR Other`. **[derived, §5.9]**
15. **Priority dominates the router ID.** Same segment with priorities 10 (1.1.1.1), 1 (2.2.2.2),
    1 (3.3.3.3): DR = **1.1.1.1**, BDR = **3.3.3.3**. **[derived, §5.9]**
16. **Priority 0 is never elected.** Priorities 0/1/1: DR = 3.3.3.3, BDR = 2.2.2.2, and the
    priority-0 router goes `Down → DR Other` **without ever entering `Waiting`**, so its wait timer
    is never armed. **[derived, §5.4, §5.9]**
17. **Election abandoned.** A segment where every router has priority 0: the election returns
    without writing anything, so `dr_id` and `backup_dr_id` stay `0.0.0.0` and every interface stays
    in `DR Other`. No neighbour reaches `Full` (because `adj_eval` finds neither end is DR or BDR),
    so the final neighbour state on all of them is exactly **`2-Way`**. **[derived, §5.9, §6.3]**
18. **DR = BDR collapse.** On a segment of one DR-eligible router, after the election
    `dr_id = own router id` and `backup_dr_id = 0.0.0.0` with `backup_dr_intf_id = −1`.
    **[derived, §5.9]**
19. **Adj_OK fan-out.** When the election changes either the DR or the BDR, every neighbour whose
    state is ≥ `2-Way` is invoked with `Adj_OK` exactly **once**; when neither changed, **zero**
    invocations. **[derived, §5.9]**
20. **`Start` on NBMA priority-0 neighbours.** On a `Non-Broadcast` interface with 4 configured
    neighbours of which 2 have priority 0, each election invokes `Start` exactly **twice**.
    **[derived, §5.9]**

### Neighbour FSM and database exchange

21. **Point-to-point bring-up, transition sequence.** Two routers, p2p, default timers. Each
    neighbour FSM must pass through exactly
    `Down → Init → DetAdj → ExStart → Exchng → Full` (6 state entries, `Loading` **skipped**
    because the request list is empty once both databases are identical) or
    `… → Exchng → Loading → Full` (7) when they are not. The interface FSM must pass through
    `Init → Down → Point-to-Point` and never enter `Waiting` or `Calc DR`. **[derived, §5.4, §6.4]**
22. **Master/slave.** With router IDs 1.1.1.1 and 2.2.2.2, after `Neg_Done` the router 2.2.2.2 is
    **master** (`master_status = true`) and 1.1.1.1 is **slave**; the slave's `sequence_num` equals
    the master's. The initial DD from each side carries flags `INIT|MORE|MASTER` (value **7**),
    because `master_status` is set to true in `ExStart` before the packet is built.
    **[derived, §6.5, §6.18]**
23. **Sequence-number arithmetic.** In `Exchange`, the master accepts a DD whose sequence number
    equals `nbr_seq_num`, silently drops one equal to `nbr_seq_num − 1`, and raises
    `Seq_Num_Mismatch` for anything else. The slave accepts `nbr_seq_num + 1`, repeats its last DD
    for `nbr_seq_num`, and raises `Seq_Num_Mismatch` otherwise. Four assertions, exact.
    **[derived, §6.18]**
24. **Slave holds its last DD for `RouterDeadInterval`.** After `Exchg_Done` on the slave, a
    duplicate DD arriving at `t + 39.9 s` is answered with a repeat; one arriving at `t + 40.1 s`
    raises `Seq_Num_Mismatch`. **[derived, §6.18]**
25. **Init-bit in Exchange.** A DD with the I bit set arriving in `Exchange` raises
    `Seq_Num_Mismatch` and the neighbour returns to `ExStart`, incrementing `sequence_num` by
    exactly **1**. **[derived, §6.2, §6.5]**
26. **`Bad_Ls_Req` truncates the update.** An LS Update whose 2nd of 5 LSAs is still on the
    neighbour's LS-request list must cause `Bad_Ls_Req` and leave LSAs 3, 4 and 5 **unprocessed**
    (database unchanged for them). **[derived, §8.12 case C]**
27. **MinLSArrival drop is silent.** Install an LSA at `t`, then deliver a strictly newer instance
    at `t + 0.5 s`: the database copy is unchanged and **no** LS Ack of any kind is sent. At
    `t + 1.5 s` the same delivery installs and floods. **[derived, §8.12 case B]**
28. **Implied acknowledgement.** On a broadcast segment where this router is `Backup` and the LSA
    came from the DR, a duplicate LSA already on the retransmission list produces exactly **one
    delayed** ack and removes the LSA from the list. If this router is `DR Other`, the same
    duplicate produces exactly **one direct** ack and the retransmission list is untouched.
    **[derived, §8.12 case D]**
29. **No ack at all.** A `Backup` interface receiving an LSA from a neighbour that is neither DR nor
    BDR sends **zero** acknowledgements and floods nothing. **[derived, §8.15]**

### LSA content

30. **Router-LSA on a two-router p2p link, 10 Mbit/s, auto cost.** Each router-LSA has exactly
    **2** link entries: one `Point_To_Point` (`link_id` = peer router ID, `link_data` = own
    interface address, cost **10**) and one `Stub_Net` (`link_id` = the masked interface address,
    `link_data` = the mask, cost **10**). Total modelled LSA size **48 bytes**. **[derived, §8.7]**
31. **Point-to-multipoint stub entry.** On a `Point To Multipoint` interface the extra stub entry
    has `link_id` = **own** interface address, `link_data` = **255.255.255.255** and cost **0** —
    not the masked network and not the interface cost. **[derived, §8.7]**
32. **Transit link.** On a broadcast segment with at least one `Full` neighbour, the entry is
    `Transit_Net` with `link_id` = **the DR's interface address** and `link_data` = own interface
    address. With no `Full` neighbour it is a `Stub_Net` with the masked network, identical to the
    `Waiting`-state entry. **[derived, §8.7]**
33. **Network-LSA ordering.** The DR's network-LSA lists its `Full` neighbours in neighbour-list
    order and **its own router ID last**; `link_state_id` is the DR's **interface address**, not its
    router ID. For 3 `Full` neighbours the attached-router list has exactly **4** entries and the
    modelled LSA size is `4 + 4·4 + 20 =` **40 bytes** (an earlier draft said 36; the mask word is
    4 bytes and is counted once, so there is no arithmetic under which 4 entries give 36).
    **[derived, §7.5, §8.8]**
34. **Network-LSA preconditions.** A `Backup` or `DR Other` interface, or a `DR` interface with no
    `Full` neighbour, originates **no** network-LSA (the create function returns nothing).
    **[derived, §8.8]**
35. **Router-LSA option bits.** B is set iff the router is an ABR; E iff it is an ASBR **and** the
    area is neither Stub nor Totally Stub; V iff a virtual link through the area has a `Full`
    neighbour. An ASBR in a Stub area produces `router_options` with the E bit **clear**.
    **[derived, §8.7]**
36. **MinLSInterval suppression.** Two router-LSA origination requests 2 s apart produce exactly
    **one** LSA; the second sets `replace = true` and schedules a regeneration at
    `first_install_time + 5 s`, where exactly **one** further LSA appears. Net count over the
    10-second window: **2**. **[derived, §8.7]**
37. **No ageing.** Install an LSA at `t = 10` and run to `t = 4000` with no topology change: the
    stored `age` is still **0** (or whatever hop count it accumulated), never 3600, and the LSA is
    never re-originated. A conforming implementation must produce **zero** refresh LSAs.
    **[derived, §8.4]**
38. **Flood ageing.** The increment happens on the **sending** side, once per flooding hop, so an
    LSA originated at R1 and received at R(k) of a chain R1–R2–…–R(k) carries
    `age = (k − 1) · (int)TransmitDelay`. Concretely, on a 5-router chain (4 hops) with
    `TransmitDelay` = 1 s on every interface: R2 sees **1**, R3 sees **2**, R4 sees **3** and R5
    sees **4**. With `TransmitDelay` = 1.9 s the per-hop increment is `(int)1.9 = 1`, so every one
    of those numbers is unchanged. Four assertions. **[derived, §8.4, §8.15]**
39. **MaxAge flush and purge.** `ospf_lsa_flush` sets the age to **3600** and re-floods; the LSA
    leaves the database only when its `rxmt_count` is 0 **and** no neighbour of the router is in
    `Exchange` or `Loading`. Construct a case with one neighbour in `Loading`: the MaxAge LSA must
    still be in the database after the flood, and must disappear on the zero-delay purge that
    follows that neighbour reaching `Full`. **[derived, §8.14, §6.9]**
40. **LSA comparison.** `compare` must return: +1 for a higher sequence number regardless of age;
    +1 when sequence numbers are equal and only the first is at MaxAge; −1 when the first is 1000 s
    older (>900); **0** when the ages differ by 900 exactly, by 899, or not at all. Five
    assertions, and the checksum must never be consulted. **[derived, §8.6]**

### SPF

41. **SPF schedule, LSA-driven, Delay 5 / Hold 10.** With `last_calc_time = 0`, an LSA installed at
    `t = 100` schedules SPF at exactly **105.0**. A second LSA at `t = 106` (after the 105
    calculation) schedules at `105 + 10 = ` exactly **115.0**, not 111. A third at `t = 120`
    schedules at exactly **125.0**. **[derived, §9.6]**
42. **SPF schedule, periodic, Hold 10.** The calculations land at `start + 10k` for integer `k`,
    i.e. the period **is** `Hold Time` and `Delay` is ignored. **[derived, §9.6]**
43. **No SPF when clean.** Calling the calculation with `dirty_flag == false` must touch nothing —
    zero route installs, zero graph builds. **[derived, §9.7]**
44. **Bidirectionality.** A router-LSA from R2 that does **not** list R1, while R1's lists R2:
    R1's SPF must not use the R1→R2 edge, so R2 and everything behind it is unreachable and R1
    installs **0** routes through it. Adding the reverse link makes the routes appear in the next
    calculation. **[derived, §9.5]**
45. **Equal-cost multipath.** A diamond R1→{A,B}→R2 with all four links cost 10: R1's entry for the
    network behind R2 must carry exactly **2** paths, with the two different next hops and the same
    cost **20**. With one link raised to 11 it carries exactly **1** path with cost **20**.
    **[derived, §9.8]**
46. **Only networks, ABRs and ASBRs.** In a single-area 5-router chain with no ABR and no ASBR, the
    OSPF routing table contains entries only for the **4** link subnets and **0** host routes to
    router IDs. **[derived, §9.8]**
47. **ABR host route.** Make R3 an ABR: R1's table gains exactly **one** more entry, `R3-router-id/32`,
    with `route_dest_type = ABR`. If R3 is also an ASBR the same entry carries
    `additional_route_dest_type = ASBR` — there is still only one entry.
    **[derived, §9.8]**
48. **Unreachable next hop keeps the entry.** A destination whose first-hop edge yields no next-hop
    address must be installed with cost `OPC_INT_INFINITY`, not dropped, and must then be removed by
    the "clear invalid entries" pass if no transit-area path improves it. **[derived, §9.8, §9.7]**

### Areas, summaries, externals

49. **Inter-area cost.** ABR entry cost 10 and a type-3 LSA with `network_cost` 25 ⇒ the inter-area
    route cost is exactly **35**, path type `Inter_Area`, administrative distance **110**.
    **[derived, §10.5]**
50. **E1 vs E2.** With the ASBR 30 away and an AS-external LSA of metric 100: as **Type 1** the
    route cost is **130**; as **Type 2** it is **100**. Changing only the metric type must change
    only that number. **[derived, §10.6]**
51. **Forwarding address.** The same LSA with a non-zero forwarding address F, where the route to F
    costs 7: the E1 cost becomes **107** and the E2 cost stays **100**. **[derived, §10.6]**
52. **Own LSAs ignored.** An AS-external LSA whose advertising router is this router contributes
    **0** routes. **[derived, §10.6]**
53. **Stub area.** A Stub area receives exactly **one** type-3 LSA for 0.0.0.0/0 with
    `network_cost` = the area's `Default Route Information.Metric` (default **1**), plus the normal
    inter-area type-3 summaries. A Totally Stub area receives exactly **one** type-3 LSA in total.
    **[derived, §10.2, §10.4]**
54. **Stub E-bit policing.** A Hello with the E bit set, arriving on a Stub-area interface, is
    dropped and the neighbour count stays **0**; so is a Hello with the E bit clear on a
    Normal-area interface. Two assertions. **[derived, §10.2]**
55. **ASBR bit suppressed in a stub area.** An ASBR whose interface is in a Stub area originates a
    router-LSA whose E bit is **0**. **[derived, §8.7]**
56. **Never summarise an area into itself.** An ABR in areas 0 and 1 originates type-3 LSAs for
    area-1 prefixes into area 0 and for area-0 prefixes into area 1, and **zero** type-3 LSAs whose
    `entry.area_id` equals the destination area's id. **[derived, §10.4]**
57. **Inter-area routes come from the backbone only.** An ABR attached to areas 1 and 2 but **not**
    to area 0 installs exactly **0** inter-area routes. **[derived, §10.5]**
58. **Default route origination.** With `Default Route Information.Status = Originate` and a default
    route present in the table, **0** type-5 LSAs are originated. With `Originate Always`, exactly
    **1** is, with the configured metric and `External Type 2`, flooded into every connected area,
    and the router's router-LSA is re-originated once with the E bit set.
    **[derived, §10.7]**

### Virtual links

59. **Virtual link comes up.** With a virtual link configured through transit area 1 to the ABR
    R4, the virtual interface stays in `Down` until R4 appears as an ABR entry in the SPF; then it
    is invoked with `Intf_Up`, goes to `Point to Point`, `virtual_interface_up` becomes true, and
    its `cost` equals the intra-area path cost to R4 exactly. **[derived, §10.8]**
60. **V bit.** Once the virtual neighbour is `Full`, the router-LSA in **both** the backbone and the
    transit area carries the V bit, and a neighbour state change on the virtual link originates a
    router-LSA in the transit area too. **[derived, §8.7, §6.10, §10.8]**
61. **Virtual-link Hello has no jitter.** Over 100 Hellos on a virtual interface the inter-packet
    time is exactly `HelloInterval` every time (variance **0**), unlike the physical interface.
    **[derived, §13]**
62. **Backbone packets on a non-backbone interface.** A packet whose area id is 0.0.0.0 arriving on
    an interface in area 1 is accepted only when the router has ≥ 2 areas; a router with 1 area
    writes the header-mismatch log and drops it. Two assertions. **[derived, §10.8]**

### Timers and jitter

63. **Hello period distribution.** Over 10 000 Hellos with `HelloInterval` = 10 s the mean
    inter-Hello time must be **10.5 s ± 0.05** and the minimum ≥ 10.0, maximum < 11.0.
    **[derived, §5.7]**
64. **First Hello.** The first Hello after an interface leaves `Down` is sent in **[0, 0.1) s**;
    over 10 000 runs the mean is **0.05 ± 0.002**. **[derived, §5.6]**
65. **Wait timer.** With `RouterDeadInterval` = 40 s the wait timer fires in **[40, 41) s**, mean
    **40.5**. **[derived, §5.8]**
66. **Inactivity timer has no jitter.** With the last Hello at `t` the neighbour goes `Down` at
    exactly `t + 40.0`, every time. **[derived, §6.8]**
67. **Silent mode.** An interface with `Silent Mode = Enabled` sends exactly **0** Hellos and still
    reaches FSM state `Point-to-Point` (or `DR Other`). **[derived, §5.6]**
68. **Sim efficiency.** With `OSPF Sim Efficiency` enabled and `OSPF Stop Time` = 300, the Hello
    count after `t = 300` is exactly **0**, the inactivity timer is not re-armed, and the
    routing-table calculation is skipped. **[derived, §11.4]**

### Statistics

69. **Rate pairs.** Every statistic of §14 is written as `(value, 0.0)` at the same time; a run
    that sends 10 Hellos produces exactly **20** samples on `OSPF Process.Hello Traffic Sent
    (pkts/sec)`, alternating 1.0 and 0.0. **[derived, §14]**
70. **Nothing at t = 0.** A packet sent at exactly `t = 0.0` updates the accumulators but writes
    **0** statistic samples. **[derived, §6.14]**
71. **Unicast vs multicast split.** A DD exchange produces samples only on the
    `Database Description …` statistics and on `Link State Update (Unicast) …` for the
    LS-Request-driven updates; a flooded LS Update produces samples only on
    `Link State Update (Multicast) …`. **[derived, §14.2]**

### End-to-end convergence

72. **Four-node chain convergence.** R1–R2–R3–R4, all p2p, 10 Mbit/s, single area 0, default
    timers, `Start Time` fixed at 5.0 s for all four. Every neighbour pair must reach `Full` and
    R1's OSPF table must hold exactly **3** network entries with costs **10, 20, 30**. The time at
    which R1's last route appears is **[needs capture]** against the real simulator; the route
    costs and count are **[derived]**.
73. **Broadcast segment convergence.** Five routers on one broadcast LAN, priorities 1, router IDs
    1…5.5.5.5. Exactly **1** network-LSA exists in the area (originated by 5.5.5.5), the DR has
    **4** `Full` neighbours, the BDR has **4**, and each `DR Other` has exactly **2** `Full`
    neighbours (the DR and the BDR) and **2** neighbours stuck in `2-Way`.
    **[derived, §6.3, §8.8]**
74. **Link failure.** Fail the R2–R3 link in test 72 at `t = 200`. R1 must lose its route to the
    R3–R4 subnet, R2 and R3 must each originate exactly **1** new router-LSA (one link entry fewer),
    and R1's SPF must run at `max(now + 5, last_calc + 10)` per §9.6. The resulting route count at
    R1 is exactly **1**. **[derived]**
75. **Determinism.** The whole of test 72 and test 73 run with 1, 2, 4 and 8 threads and 1, 2 and 4
    partitions must produce **bit-identical** scalar and vector outputs, as `sim/CONTRACT.md`
    requires. This is the test that the per-router LSA sequence counter of §17.4 exists to make
    possible.

---

## 19. What I could not verify, and why

### 19.1 Not in the extracted library at all

1. **The `prg_djk` tie-break.** `prg_djk_single_source_compute` and `prg_djk_next_hops_get` are
   kernel/package code, not model code; `~/opnet_std/std` contains only the headers' *users*, not
   `prg_djk.c`. So I know the *interface* (weights, a consider hook, a vector of equal-cost
   first-hop edges, a path cost) but **not**: how ties between two paths of identical cost are
   ordered inside the returned vector, whether the vector is capped, whether the cache
   (`prg_djk_graph_cache_enable`) changes the result, or what `prg_djk_path_cost_get` returns for an
   unreachable vertex other than that the model tests it against `−1`. Our implementation must pick
   a documented order (I recommend: edges in graph insertion order) and this must be checked against
   a real run before any multipath comparison is trusted.
2. **`prg_graph`, `prg_bin_hash`, `prg_vector` iteration orders.** `prg_graph_vertex_all_get` and
   `prg_graph_edge_all_get` return vectors whose order decides the order of route installation and
   of edge weighting. I assumed insertion order; **unverified**.
3. **Whether `op_pk_total_size_get` counts an unset structure field's declared size.** This decides
   whether a non-MANET Database Description packet is 352 bits (including the 96-bit `MDR_TLV`
   field) or 256 bits. OPNET's own MTU arithmetic uses 256
   (`ospf_message_dd_header_size`), which suggests the unset field does not count, but the two
   numbers are used in different places and I could not confirm the kernel's rule from the
   extracted files. Acceptance test 10 uses the 256-bit figure, which is the one the model itself
   relies on.
4. **`oms_dist_load_from_string` / `oms_dist_outcome` semantics** beyond "parses the standard
   distribution strings"; in particular whether the `Start Time` draw comes from a per-process or a
   shared RNG stream. That decides whether two OSPF processes in one node get correlated start
   times.
5. **`Oms_Dim_Stat_Reg`'s grouping rules** — how the `(group, name, annotation)` triple becomes a
   result-file statistic name, and what `Oms_Dim_Stat_Annotate` adds on top. The names in §14 are
   the strings passed in, which is what our port should expose, but the exact rendered name in a
   results file is unverified.
6. **What `op_pro_invoke` does with a partly uninitialised argument-memory struct.** Both
   `ospf_interface_process_invoke` and `ospf_neighbor_process_invoke` (§5.13, §6.22) pass a
   **stack-local** invoke-info struct in which only the event member is set. The FSMs read only
   that member on the parent-invocation path, so it works, but whether the kernel copies the struct
   or keeps the pointer — and therefore whether anything may read the other members later — is
   **unverified**. Our port should pass only the event on this path and never widen it.
7. **`ip_rte_intf_user_metrics_get`'s `bandwidth` units** are stated by the code's own comment
   (a comment says kilobits per second, and the code multiplies by 1000) and `delay` likewise
   (a comment says tens of microseconds, and the code multiplies by 1e-5); I did not
   confirm these against the IP attribute definitions.

### 19.2 Simulation attributes whose defaults I could not read

`IP Routing Table Export/Import` and `LSP Routing Protocol` live in the simulation-attribute set,
not in `ospf_v2.pr.m`, so §12.1 lists their names and effects but **not their declared defaults**.

The four log-message limits are off this list too: their *declared* GUI defaults are still unknown,
but the value each handle gets when the attribute is absent is now verified — `[log.ex]` seeds all
four locals with **25** and the LSDB-export limit with **1000** before reading anything.

`OSPF Sim Efficiency` and `OSPF Stop Time` are **no longer on this list**: the fact-check found the
model's own fall-back values (`OSPFC_SIM_EFF_DEFAULT = OPC_TRUE`,
`OSPFC_STOP_TIME_DEFAULT = 260.0`) in `[sup.ex]`, and §12.1 now states them. What is still
unverified for those two is only the *declared GUI default*, which may differ from the fall-back
the code uses when the attribute is missing.

### 19.3 Deliberately out of scope

8. **OSPFv3.** Every v2/v3 switch is noted where it occurs, but the v3 LSA types (6–10), the
   `ospf_v3_support.ex.c` / `ospf_lsa_v3.ex.c` / `ospf_v3_ot_support.ex.c` paths, the 120-bit v3
   header and the link-local Link-LSA scope are **not specified here**.
9. **MANET / MDR.** `ospf_interface_mdr_elect`, the BFS-based MDR/BMDR selection, the LLS TLV
   block, differential Hellos, the per-neighbour ack list and the MANET flooding rules occupy about
   1500 lines of `ospf_interface_v2.pr.c` and large parts of the Hello and DD handlers. I read
   enough of them to state where they branch and that a v2 process rewrites a MANET interface to
   point-to-point (§12.4), but the algorithm itself is **not specified**. It is also OSPFv3-only in
   practice.
10. **MPLS / CSPF / traffic engineering.** `cspf_support.ex.c` (1665 lines), the TE metric, the
   resource classes, the IGP-shortcut route path
   (`ospf_rte_table_node_entries_w_igp_scuts_add`), `ip_te_significant_change_notify_*` and the
   `SIG_CHANGE` arc of §6.4 are named but not specified.
11. **`ospf_ot_support.ex.c` / `ospf_v3_ot_support.ex.c`** (the OPNET "object tree"/GUI inspection
    support, 1205 + 1181 lines) and `ospf_rte_map_support.ex.c` (route maps, 330 lines). Route maps
    are reachable from `Route Map / Route Policy` attributes, so a redistribution policy configured
    through them is **unspecified** here.
12. **`ospf_v3_support.ex.c`'s `ospf_v3_inter_area_link_state_id_get`** is used on the v2 default-route
    path too (`ospf_default_route_lsa_create` calls it unconditionally before the comment says v2
    sets the link state id elsewhere). What that does to a v2 default-route LSA's
    `link_state_id` is **unverified** and worth a focused read before implementing §10.7.

### 19.4 Read but not exhaustively

13. **`ospf_rte_table_v2.ex.c` is 7225 lines** and I read roughly 1500 of them: the main
    calculation, the node-entry pass, the inter-area and external cost arithmetic, the summary
    generation and the structure definitions. **Not** read line by line: `ospf_rte_paths_corroborate`
    (387 lines) and `ospf_rte_paths_incremental_add` (328 lines), which decide exactly which
    add/delete reaches IP's forwarding table and in what order; `ospf_rte_ptree_and_ip_rte_update`
    (409 lines); `ospf_rte_table_stale_entries_clear`; `ospf_rte_table_transit_area_rtes_add`
    (190 lines, §10.5 states only its purpose and when it runs). An implementation that must match
    OPNET's *incremental* forwarding-table updates — rather than its final table — needs those
    four functions read.
14. **`ospf_process.pr.c`'s `ospf_ext_route`** (redistribution processing, ~150 lines) and
    `ospf_failure_recovery` (~300 lines): I verified where they are called from and what interrupt
    drives them, not their bodies. The exact set of LSAs a node re-originates on recovery is
    therefore **unverified**.
15. **`ospf_area_v2.ex.c`'s `ospf_area_lsa_install`** (~480 lines): I verified what it does
    (replace, timestamp, statistic, purge from retransmission lists, mark dirty, schedule SPF) from
    its call sites and its surroundings, but not every branch — in particular which list a type-5
    LSA lands on when the originating area differs from the receiving one.
16. **`ospf_pkt_sup.ex.c`** (623 lines of field-structure create/copy/destroy/print): read only for
    the structure layouts in §7.
17. **`ospf_sup.ex.c`** (147 lines) and `ospf_error.ex.c` (37 lines): the fact-check read
    `ospf_sup.ex.c` in full for the two simulation-attribute getters of §12.1; `ospf_error.ex.c`
    is still only skimmed.
18. **The live simulator.** Nothing in this document was checked against a running OPNET: no
    scenario was built, no `op_runsim` executed, no `.ov`/`.os` output parsed. Every number marked
    **[needs capture]** in §18, and every absolute convergence time, is therefore a prediction from
    the sources only. The reference-capture work described in `sim/HANDOFF.md` ("Next steps", item
    1) is the right place to settle them.

### 19.5 Claims that rest on a grep rather than on reading every line

These are negative facts, and a negative fact from a grep is only as good as the pattern. Each was
checked with a case-insensitive grep over all of `~/opnet_std/std/ospf/` and
`~/opnet_std/std/include/ospf*.h`:

- authentication: pattern `authenticat|auth_type|md5` → one comment line (§11.1);
- graceful restart: pattern `graceful|hitless|\bnsf\b` → nothing (§11.2);
- NSSA: pattern `nssa` → two comment lines in `ospf_defs.h` (§10.3);
- LSA refresh: pattern `OSPFC_LS_REFRESH_TIME` → the `#define` only (§8.4);
- external route tag: pattern `ROUTE_TAG|route_tag` → the `#define` only (§8.10);
- OSPF ICI formats: `find ~/opnet_std/std -name 'ospf*.ic.m'` → nothing (§1, §7.7).

If any of these patterns misses a synonym the corresponding "not modelled" claim is wrong, so they
are listed here rather than presented as settled.

---

## 20. Corrections from the implementation (wave 4, module `ospf`)

Written while implementing `sim/modules/ospf` from this document. Every item was re-read at the
cited site in `~/opnet_std/std/ospf/` and is **VERIFIED** there; the line numbers are from the
same extracted copy the rest of this document cites. Each one changes an earlier section, so
read this appendix together with the section it corrects.

### 20.1 §6.18 — the neighbour state is read **once**, before the three blocks

§6.18 presents the ExStart, Exchange and Loading/Full blocks as successive `if nbr.state == …`
tests. They are not: the handler reads the state into a local variable once, re-reads it only
after the `Init` → `Two_Way_Rcvd` step, and the three blocks all test that **snapshot**.
**VERIFIED** `[proc.c]` lines 2787 (first read), 2806 (the only re-read, inside the `Init`
handling) and the tests at 2883, 2983 and 3135.

This is load-bearing, not cosmetic. `Neg_Done` moves the neighbour to `Exchange` inside the
ExStart block; if the state were re-read, the Exchange block would then validate the very packet
that finished the negotiation, see its `I` bit set and raise `Seq_Num_Mismatch`. The exchange
could never finish. An implementation that follows §6.18 literally deadlocks in `ExStart`.

### 20.2 §6.18 — the slave's `packets_to_send` arithmetic

§6.18 writes `packets_to_send := |dbase_sum_list| * 160 / (mtu_bits - 256) + 1`, which is right,
but it is easy to read as `|list| / headers_per_packet + 1`. Those are different: the division
happens **before** the truncation. For a list that fits in exactly one packet the first form
gives 1 and the second gives 2, and a slave that computes 2 sets the MORE bit on a list it has
already sent in full — so the exchange never ends. **VERIFIED** `[proc.c]` lines 3391–3393,
where the expression is `(int)(list_size * lsa_header_size / (mtu_bits - dd_header_size)) + 1`.
`intf_mtu` is in **bits** (`(intf_ptr->mtu) * 8`, line 2708).

Also verified at the same site: the `|| num_dbase_sum == 0` disjunct of the branch test reads the
**stale** count sampled before the carried headers were processed (line 3127), not a fresh one.

### 20.3 §6.18 and §18 test 24 — when the slave's hold window is observable

The implied acknowledgement trims `last_dd_lsa_header_index` headers off the summary list for the
**master and the slave alike**: the loop sits outside the master-only guard that cancels the
retransmission timer. **VERIFIED** `[proc.c]` lines 3089–3113. The slave sets
`last_dd_lsa_header_index` to the number of headers it sent, both on the "everything fits" branch
(line 3409) and on the MORE branch (line 3449).

Consequence: the slave's summary list is non-empty at `Exchg_Done` **only** when its final reply
still carried headers, i.e. only when the exchange needed two or more slave DD packets. With a
database that fits in one DD the list is empty by then, `ospf_neighbor_dbase_sum_free` frees
nothing, and a duplicate DD after `Exchg_Done` raises `Seq_Num_Mismatch` **immediately** rather
than after `RouterDeadInterval`.

Acceptance test 24 therefore needs an extra precondition: the database must need more than one DD
packet from the slave. Our test builds exactly that (a 60-byte MTU, so one header per DD, and two
LSAs in the database) and then checks both halves of the window.

### 20.4 §8.12, §8.15 and §16 — an AS-external LSA is flooded only into the area it arrived in

`ospf_lsa_list_process` floods with `ospf_area_flood(area_ptr, …)` for the **receiving** area
only, for every LSA type including type 5. **VERIFIED** `[lsa.ex]` line 1575 and the call sites
at 1293, 1642, 1652 and 2935, none of which iterate the router's areas. So a type-5 LSA does not
cross an area boundary in this model, although its scope is nominally the whole AS.

What makes an inter-area external route work anyway is that the AS-external list is **router-wide**
and that installing one such LSA immediately runs the single-LSA external pass
(`ospf_rte_table_inter_area_external_rtes_add`) at install time — **VERIFIED** `[area.ex]` lines
850–860, together with the comment there that the result is used locally until the next full
recomputation. A router that never receives the LSA itself never learns the route.

This belongs in §16 as a further deliberate simplification: **an AS-external LSA has area scope
in practice**.

### 20.5 §8.14 and §18 test 39 — which purge the "nobody is exchanging" condition guards

`ospf_lsa_max_age_purge` has **no** condition on neighbours being in `Exchange` or `Loading`: it
deletes every MaxAge LSA with `rxmt_count == 0` from the three lists and nothing else.
**VERIFIED** `[lsa.ex]` lines 1177–1258, read in full again. The "no neighbour is exchanging"
condition lives in its two callers' surroundings instead: in
`ospf_neighbor_max_age_lsa_handle` (§6.9) and in the end-of-flood removal of §8.15.

Acceptance test 39's "must still be in the database" half is therefore about the purge a
neighbour schedules on reaching `Full`, not about `ospf_lsa_max_age_purge` itself.

### 20.6 §18 test 14 — the first election of a fresh segment has no BDR

Test 14 states the converged result (DR 3.3.3.3, BDR 2.2.2.2), which is what the segment settles
on once the Hellos carry the neighbours' declarations. The **first** election runs on all-zero
declarations: no neighbour declares itself DR, so the DR search finds nothing, the Backup search
picks the highest-id candidate, step 3 promotes it to DR, and the tie collapse of §5.9 then
clears the Backup DR. So one election on a fresh segment gives DR = the highest router id and
**no** BDR at all, and only the next one gives the pair the test names. Our tests assert both
rounds.

### 20.7 Deviations our port makes deliberately

These are implementation choices, not corrections to the document; they are listed here so the
next reader finds them in one place, and in full in `sim/docs/ospf.md`.

1. **The LSA sequence counter is per router**, not one counter for the whole simulation (§8.3).
   §17.4 asks for this: a single mutable integer touched by every partition cannot be
   deterministic. Each router's counter starts at 0 and the synthetic stub LSAs of §9.3 still
   consume numbers from it, so an SPF run still advances it exactly as the reference model's does.
2. **Timer handlers draw their jitter from the owning process's own RNG stream** rather than
   through `op_dist_uniform`, because a call interrupt has no "current process" in our KP layer.
   It is the same stream, drawn at the same points and in the same order.
3. **`op_pk_nfd_size_set` is not needed.** §17.5 lists it as blocking. Instead each member of the
   model's `fields` structure is a named field of our packet format, the LSA and LSA-header lists
   travel as one variable-length byte field, and the modelled size is set with the layer's
   abstract-size override. Every size of §7 comes out exactly right.
4. **Only `Network` entries are pushed into IP's forwarding table**; the ABR and ASBR host
   entries stay inside the OSPF routing table, where §9.8 puts them.
5. **The neighbour process model's bootstrap state is named `Bootstrap`**, because our FSM engine
   needs distinct state names and the reference model calls both state 2 and state 9 `Init`.
6. **Every state of all five models carries an explicit default self-arc**, as §17.2 requires,
   and the executives that would otherwise run on a stale invocation are guarded by the event.
7. **An NSSA area configuration is refused** instead of reproducing the half-configured state
   §10.3 describes.
8. **The notification log reads the results and low-level limits under their own names**, fixing
   the copy-paste bug of §12.1 / §16 item 30.
9. **Every diagnostic text is ours, not the reference model's.** A trace or warning sentence is
   expression, not interface: `sim/CONTRACT.md` forbids reproducing it, so §15.3 and §15.4 record
   what each entry reports and the `msg::` function that writes our wording, and a test asserts
   the trace tag and the writer name. Statistic, attribute, constant and log-subcategory names
   *are* interface and are reproduced exactly.
10. **The intra-area pass keeps the cheaper of two areas' routes** (§20.10).
11. **An external path type is compared both ways and is rewritten on a win** (§20.8).
12. **A torn adjacency releases its retransmission counts** (§20.9).
13. **A summary or AS-external installation dirties the routing table only when this router did
    not originate the LSA** (§20.11).

### 20.8 §10.6 — the external pass compares, and the type-1 preference is applied both ways

§10.6's pseudo-code ends at "add/replace the routing-table entry", which is too loose, and the
reference model's own comparison (`[rte.ex]` 2150-2260, read in full) is asymmetric. What it
actually does, before `ospf_rte_paths_incremental_add`:

```
if existing.path_type in {Intra_Area, Inter_Area}: continue          # RFC 2328 16.4 (6)(a)
if existing.path_type == Type_1_External:
    if candidate is Type_2_External: continue                        # 16.4 (6)(b)
    if existing.cost <  candidate.cost: continue
else:                                       # existing is Type_2_External
    if existing.cost <  candidate.cost: continue
    if existing.cost == candidate.cost: compare the cost to the two ASBRs   # 16.4 (6)(d)
incremental_add: cheaper -> overwrite cost and paths, equal -> merge the paths
```

Two things follow that matter. The type-1 preference is tested in **one direction only**: an
existing E1 is kept against an E2 candidate, but an existing E2 is given up for an E1 candidate
only when the E1 is also cheaper. So with one ASBR announcing E1 and another E2, the winner
depends on which type-5 LSA the router saw first. And `ospf_rte_paths_incremental_add` never
assigns `path_type`: a cheaper candidate rewrites the cost and the paths and leaves the entry
labelled with the metric type of whichever LSA created it.

**Our port deviates on both points**, deliberately: the type-1 preference is applied both ways
(RFC 2328 16.4 (6)(b) says "always"), and a candidate that wins also writes its `path_type`. The
result is then a function of the network and not of LSA arrival order. Both external types carry
the same administrative distance, so nothing outside the OSPF table can tell. The equal-cost tie
merges the two ASBRs' next hops, as the reference does; the reference's further tie-break on the
cost to the ASBR itself (16.4 (6)(d)) is not implemented, because an exact tie in both the
external cost and the ASBR cost makes the two exits equally good.

### 20.9 §6.12, §6.13 and §8.11 — nothing in the reference gives `rxmt_count` back on a list clear

§8.11 defines `rxmt_count` as the number of neighbour retransmission lists an LSA sits on, and
§8.14 removes a MaxAge LSA only at zero. The only two sites in the reference that decrement it
are `ospf_neighbor_lsa_rxmt_remove` (`[nbr.ex]` 1589) and `ospf_lsa_neighbor_rxmt_list_purge`
(`[lsa.ex]` 1045) — **VERIFIED** by `grep -n rxmt_count ospf/*.c`, which finds no other. In
particular `ospf_neighbor_ls_list_clear` (`[nbr.ex]` 952) only removes the cells, and it is what
both `ospf_neighbor_adj_tear` (`[nbr.c]` 757) and the `Down` enter executive (`[nbr.c]` 875) use.
So in the reference a torn adjacency, or a neighbour going down, leaks one count per LSA it was
still retransmitting, and since OPNET never ages an LSA with time (§8.4) that LSA is pinned in
the database for the rest of the run.

**Our port deviates**: one `neighbor_rxmt_list_release` decrements and clears, and all four sites
(`neighbor_adj_tear` and the `Down`, `Init` and `ExStart` enter executives) call it, so the count
always equals the number of lists the LSA is on.

### 20.10 §9.8 — the prefix-tree node, and what happens to a destination reachable in two areas

§9.8's `entry_add` is keyed on (destination, mask, destination type) and §9.2 keeps `area_id` on
the entry, which reads as though the area were part of the key. It is not: the key is the
prefix-tree node plus the destination-type pair, and `ospf_rte_in_ptree_entry_add` (`[rte.ex]`
2950-3010, read in full) stores a second route for the same node in the existing route's
`new_rte_entry_ptr` — last writer wins. Since `ospf_rte_table_calc` walks the areas in area-list
order, a destination this router can reach in two of its areas takes the cost of whichever area
is walked last, however much worse that is, and the inter-area pass then costs the backbone's
summaries against it.

**Our port deviates**: the paths are built before the entry is touched, and the cheaper of the
two costs is kept, with equal costs merged into one multipath entry. The same network therefore
always gives the same table.

### 20.11 §8.17 — which LSA installations dirty the routing table

§8.17 reads as though every installation set `dirty_flag` and armed the SPF timer. It does not:
`ospf_area_lsa_install` (`[area.ex]`, read in full) sets them in the `Router_Links`,
`Network_Links` and (v3) `Intra_Area_Prefix_Links` arms only. A `Network_Summary_Links`,
`ASBR_Summary_Links` or `AS_External_Links` installation instead answers with a single-LSA
incremental route add (`ospf_rte_table_inter_area_rtes_add` or
`..._inter_area_external_rtes_add` with a `dest_id`), which updates the current version of the
route and IP's table directly and schedules no calculation at all.

That is load-bearing: `ospf_rte_table_summary_lsa_generate` re-originates and installs an ABR's
whole summary set on every SPF run, and if those installations armed the next run the ABR would
never settle.

**Our port has no incremental pass**, so a summary or AS-external installation dirties the table
and arms the calculation — but only when this router did **not** originate the LSA. A
self-originated summary changes nothing in this router's own table (the inter-area pass skips its
own LSAs), so suppressing it there costs nothing and is what makes an ABR quiesce.

### 20.12 §6.11 — one LSA per packet boundary is skipped, and that is the reference's behaviour

The batching loop of §6.11 breaks out of the inner `for` at index `ctr` when the next LSA would
not fit the MTU, **without** adding `ls_transmit_list[ctr]`, and then advances with
`lsa_index := ctr + 1`. The LSA that triggered the break is therefore dropped from that whole
pass and waits a full RxmtInterval, and its age is not advanced by TransmitDelay either. That is
exactly what `ospf_neighbor_lsa_rxmt` does (`[nbr.ex]` 1443-1520, read in full: `lsa_index =
ctr+1`), and the sibling batcher in `ospf_area_flood` does **not** do it. Our port reproduces the
quirk; it is not a defect of ours. Reaching it needs more than 20 eligible LSAs on one
retransmission list at the default 1500-byte MTU.
