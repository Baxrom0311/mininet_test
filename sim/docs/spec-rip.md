# spec-rip — OPNET Modeler 14.5 RIP (`rip_v3`, `rip_udp_v3`, `rip_ng`)

Behaviour specification for a from-scratch NetLab `rip` module, written from a study of the real
OPNET 14.5 standard model library on this machine (`~/opnet_std/std/rip/`,
`~/opnet_std/std/include/`, plus one router node model under `~/opnet_std/std/inet/`). Everything
below is a paraphrase in our own words; no OPNET text, code, comment or model file is reproduced.
Identifier names (states, events, attributes, statistics, packet fields, constants) are kept
verbatim, because our implementation must expose the same names — that is a fact about the
interface we have to reproduce, not copied prose.

The reader is an engineer who will implement RIP in C++23 on the NetLab process/FSM engine
(`sim/docs/process.md`) without ever looking at OPNET.

## Source tags

Every claim carries a tag naming the file it came from, and is marked **VERIFIED** (I read it in
that file and say what I saw) or **UNVERIFIED** (inference, RFC knowledge, or something the files
do not show). Unmarked rows of a table inherit the marking stated for the table.

| tag | file (under `~/opnet_std/std/`) | how read |
|---|---|---|
| `[rip.h]` | `include/ip_with_rip_v3.h` (158 lines) | read in full |
| `[sup.h]` | `include/rip_support.h` (62 lines) | read in full |
| `[ot.h]` | `include/rip_ot_support.h` (36 lines) | read in full |
| `[log.h]` | `include/rip_notif_log_support.h` (98 lines) | read in full |
| `[ng.h]` | `include/rip_ng.h` | read to the route-entry structure |
| `[v3.c]` | `rip/rip_v3.pr.c` (6173 lines) — generated C of the root process | header block, state-variable block and the whole FSM block read line by line; every function in the function block read except the print/ODB helpers and the tail of `rip_redist_get_best_route` |
| `[udp.c]` | `rip/rip_udp_v3.pr.c` (1154 lines) | header block, state variables and all five states read in full |
| `[ng.c]` | `rip/rip_ng.pr.c` (4803 lines) | FSM block only |
| `[sup.c]` | `rip/rip_support.ex.c` (289 lines) | read in full |
| `[ot.c]` | `rip/rip_ot_support.ex.c` (209 lines) | read to the table and column definitions |
| `[log.c]` | `rip/rip_notif_log_support.ex.c` (1139 lines) | log-handle creation read in full; the entry-write bodies read by their first paragraph |
| `[dgram.c]` | `rip/udp_dgram_sup.ex.c`, `include/udp_dgram_sup.h` | read in full |
| `[pk]` | `rip/rip_message2.pk.m` (2516 B), `rip/udp_dgram_v2.pk.m`, `rip/ripng_message2.pk.m` | binary; decoded with `strings -t d` plus a hand `xxd` walk of the type/length/data token stream |
| `[ici]` | `rip/udp_command_v3.ic.m`, `rip/udp_command_inet.ic.m`, `rip/ripng_timer_event_ici.ic.m`, `ip/ip_ext_route.ic.m` | ICI formats are near-plain text; read with `strings -t d` |
| `[attr]` | `rip/rip_v3.pr.m` (412 053 B, binary) | attribute interface decoded with `strings -n 2 -t d`; every default and symbol value quoted below was then confirmed by `xxd` at the byte offset, IEEE-754 big-endian doubles decoded by hand |
| `[nd]` | `inet/atm4_ethernet2_gtwy_adv.nd.m` | `strings`: module names, process models, stream names, promoted statistics |
| `[ipc.h]` | `include/ip_cmn_rte_table.h`, `include/ip_rte_v4.h`, `include/udp_api.h` | greped for the constants quoted |
| `inferred` | not in the files | marked UNVERIFIED everywhere it appears |

Three things shape the whole port and are worth stating up front.

1. **RIP is a single flat process.** There is no child process per interface and no child per
   neighbour: `rip_v3` is one FSM with 12 states that owns every interface, every route and every
   timer in the node. The only child it ever creates is `rip_ng` (IPv6), and only when the node has
   IPv6 enabled. **VERIFIED** `[v3.c]` (the whole FSM block; the single `op_pro_create` call names
   `"rip_ng"`).
2. **RIP has no ICI of its own.** The only RIP-family ICI format in the library is
   `ripng_timer_event_ici.ic.m` (RIPng's, one field). RIP talks to UDP through `udp_command_v3` and
   receives redistribution through IP's `ip_ext_route`. **VERIFIED** directory listing of
   `~/opnet_std/std/rip/`, `[ici]`.
3. **The UDP under RIP is `rip_udp_v3`.** In the router node models that run RIP, the module named
   `udp` runs the process model `rip_udp_v3`; no file named `udp*.pr.*` exists in the extracted
   library at all. It is a complete connectionless UDP for every higher layer in the node — RIP,
   RIPng, DHCP, HSRP, RRP, TPAL — not a RIP-private shim. **VERIFIED** `[nd]` (module and process
   names, and the stream names `rip_to_udp`, `udp_to_rip`, `ip_encap_to_udp`, `udp_to_ip_encap`),
   directory listing.

## Table of contents

1. Model hierarchy: what runs where
2. Constants, enumerations and data structures
3. `rip_v3` — state table
4. `rip_v3` — what each executive does
5. `rip_udp_v3` — state table and the UDP binding
6. Packet formats
7. ICIs
8. The RIP route table, metric handling and route preference
9. Timers
10. Output processing: split horizon, poison reverse, auto-summary, compatibility
11. Input processing: Response and Request
12. Redistribution in and out
13. Failure and recovery
14. Attributes: exact names, types, symbols and defaults
15. Statistics
16. Simulation log messages and ODB traces
17. RIPng (`rip_ng`) — scope note
18. Deliberate simplifications versus RFC 1058 and RFC 2453
19. How this plugs into the existing NetLab modules; missing `op_*` KPs
20. Acceptance tests
21. What I could not verify, and why

---

## 1. Model hierarchy: what runs where

**VERIFIED** `[nd] [v3.c] [udp.c]`.

| level | where | process model | role |
|---|---|---|---|
| — | module `ip` | `ip_dispatch` (IP's own) | owns the interface table, the common route table, the redistribution matrix; wakes RIP with a remote interrupt |
| — | module `ip_encap` | `ip_encap_v4` | protocol multiplexer between IP and the transports |
| 0 | module `udp` | `rip_udp_v3` | connectionless UDP: port table, datagram encapsulation, demultiplexing to the owning higher layer |
| 0 | module `rip` | `rip_v3` | the whole of RIP: attribute parsing, per-routing-instance route tables, all timers, output and input processing, failure and recovery, redistribution |
| 1 | child of `rip_v3` | `rip_ng` | RIPng (IPv6), created only when the node has IPv6 active |

Inside `rip_v3` the stream indices are **discovered, not hard-coded**: `rip_sv_init` finds the one
process in the node whose registry attribute `protocol` is `"udp"`, takes its module objid, and
asks `oms_tan_neighbor_streams_find` for the (`input_strm`, `output_strm`) pair between the two
modules. Zero or more than one such process ends the simulation with an error after writing a log
entry. The header block also defines `RIP_INSTRM` = 0 and `RIP_OUTSTRM` = 0, but they are dead:
the discovered values are what is used. **VERIFIED** `[v3.c]`.

`rip_udp_v3` does the mirror of this for `ip_encap` (registry attribute `protocol` equal to
`"ip_encap"`, first element of the discovered list). **VERIFIED** `[udp.c]`.

### 1.1 Multiple routing instances (VRF)

One `rip_v3` process serves **all** routing instances of the node. `process_params_array` is an
array of `RipT_Process_Params*` of length `num_VRFs + 1`; the global (non-VRF) instance sits at
index `global_routing_instance_index`, which is `num_VRFs` on a provider-edge node and `0`
otherwise. Elements for routing instances that no RIP process is configured for stay null.
The state variable `current_routing_instance` is set at the top of every event from the event
state, the receiving interface or the redistribution route table, is used by every `VERSION`,
`TIMEOUT_VAL` and `RIP_RTE_TABLE` shorthand, and is reset to the sentinel `-1000` on entering
`wait` so that a stale value cannot be used. **VERIFIED** `[v3.c]`
(`rip_rte_process_params_alloc`, `rip_process_info_read`, the `wait` enter executive).

For our port VRF is out of scope (`sim/docs/ip.md`, "Known gaps"), so the array has exactly one
element and `current_routing_instance` is always 0. Everything below describes the single-instance
case and names the places where the instance index is taken from the event.

---

## 2. Constants, enumerations and data structures

### 2.1 Constants

**VERIFIED** `[rip.h] [sup.h] [v3.c] [ipc.h]`.

| name | value | where | meaning |
|---|---|---|---|
| `RIPC_COMMAND_REQUEST` | 1 | `[rip.h]` | `command` field value |
| `RIPC_COMMAND_RESPONSE` | 2 | `[rip.h]` | `command` field value |
| `RIPC_METRIC_INFINITY` | 16 | `[rip.h]` | unreachable |
| `RIPC_MAX_METRIC` | 16 | `[sup.h]` | clamp applied by a route-map metric assignment |
| `RIPC_PORT_NUMBER` | 520 | `[rip.h]` | RIP UDP port, used as **both** local and remote port |
| `RIPNGC_PORT_NUMBER` | 521 | `[v3.c]` | RIPng UDP port; packets from this port are handed to the child |
| `RIPC_REGULAR_ROUTE_UPDATE` | 10000 | `[v3.c]` | self-interrupt code |
| `RIPC_TRIGGERED_UPDATE` | 10001 | `[v3.c]` | self-interrupt code |
| `RIPC_RTE_TIMEOUT` | 10002 | `[v3.c]` | self-interrupt code for both the route-invalid and the flush timer |
| `RIPC_RTE_UPDATE_SIZE` | 160 | `[v3.c]` | bits charged per route entry (20 bytes) |
| `RIPC_MAX_NUM_UPDATES` | 25 | `[v3.c]` | route entries per message |
| `RIPC_MCAST_ADDRESS` | `224.0.0.9` | `[v3.c]` | RIPv2 destination |
| `RIPC_INVAL_TAG` | 0 | `[v3.c]` | `route_tag` written for a RIPv1 entry |
| `RIPC_VAL_TAG` | 1 | `[v3.c]` | `route_tag` written for a RIPv2 entry |
| `RIPC_TIMER_INFINITY` | 1e100 | `[v3.c]` | a timer value that means "never schedule" |
| `CONNECTION_CLASS_1` | 1 | `[rip.h]` | connection class RIP asks UDP for, so that an ATM network gives routing traffic a thin connection; application data uses class 0 |
| `IPC_EXT_RTE_REMOTE_INTRPT_CODE` | -100 | `[ipc.h]` | remote-interrupt code IP uses to push a redistributed route |
| `IP_IMPORT_TABLE` | 1 | `[ipc.h]` | remote-interrupt code for "the table will be imported" |
| `IP_RTE_TABLE_EXPORT_IMPORT_NOT_USED` / `_EXPORT` / `_IMPORT` / `_NON_DET` | 0 / 1 / 2 / -1 | `[ipc.h]` | values of the simulation attribute `IP Routing Table Export/Import` |
| `UDPC_COMMAND_CREATE_PORT` | 1 | `[ipc.h]` | remote-interrupt code RIP sends to UDP |
| `UDPC_IND_NONE` / `_SUCCESS` / `_EADDRINUSE` | 0 / 1 / 2 | `[ipc.h]` | `status` returned in the command ICI |
| `UDPC_PORT_UNSPEC` | -1 | `[ipc.h]` | "no port" |
| `UDPC_MAX_PAYLOAD` | 524216 | `[ipc.h]` | (65535 - 8) x 8 bits |
| `RIPC_COST_SAME_AS_PARENT` and the five other `*_SAME_AS_PARENT` | -1 | `[v3.c]` | reserved for subinterface attributes; **dead in this version** — no code reads them |
| `RIPC_REDIST_METRIC_NOT_CONFIGURED` | -1 | `[v3.c]` | local constant inside `rip_redist_set` |

### 2.2 Enumerations

**VERIFIED** `[v3.c]` (header block).

```
RipT_Compatibility      : RipC_Bcast = 1, RipC_Both = 2
RipT_Version_Mode       : RipC_None = 0, RipC_RIPv1 = 1, RipC_RIPv2 = 2,
                          RipC_RIPv1_2 = 3, RipC_RIP_default = 4
RipT_Sim_Eff_Mode       : RipC_Sim_Eff_Disabled = 0, RipC_Sim_Eff_Enabled = 1
RipT_Advertise_Mode     : RipC_Actual = 0, RipC_Split_Horizon = 1,
                          RipC_Split_Horizon_With_Poison_Reverse = 2
RipT_Operational_Mode   : RipC_Mode_Listen_Only = 0, RipC_Mode_Active = 1,
                          RipC_Mode_Disabled = 2
RipT_Type (log support) : RipC_Type_Rip = 0, RipC_Type_Ripng = 1
```

The numeric values matter: they are exactly the symbol values of the corresponding attributes
(§14), so an attribute is read straight into the enum with no mapping table.

### 2.3 Route entry — `RipT_Rte_Entry`

**VERIFIED** `[rip.h]`.

| field | type | meaning |
|---|---|---|
| `intf_rcvd` | `int` | index into IP's interface table of the interface the update came in on; also the outgoing interface for the route |
| `intf_name` | `char*` | that interface's full name (a borrowed pointer into IP's interface record, never owned) |
| `dest_net_addr` | `IpT_Address` | destination network address |
| `dest_net_smask` | `IpT_Address` | destination mask |
| `next_addr` | `IpT_Address` | next hop; `IPC_ADDR_INVALID` marks a redistributed route |
| `metric` | `int` | 0..16, 16 = unreachable |
| `route_change_flag` | `Boolean` | include this entry in the next triggered update |
| `garbage_collection_started` | `Boolean` | the flush timer is running, the route is already poisoned |
| `timer` | `Evhandle` | the one timer handle; it is **either** the route-invalid timer **or** the flush timer, never both |
| `route_tag` | `int` | written as 0 for a RIPv1-sourced entry and 1 for a RIPv2-sourced entry (§18.6) |
| `permanent` | `Boolean` | set when the route was learned on an interface with `Triggered Extension` enabled; such a route is never aged |

There is exactly **one** entry per (destination, mask length): the table is an `oms_ptree` of
depth 32 keyed by address plus mask length. **VERIFIED** `[sup.h] [sup.c] [v3.c]`
(`rip_rte_table_create` builds a prefix tree of depth 32; `Rip_Rte_Table_Entry_Insert` adds by
address plus mask length).

### 2.4 Route update — `RipT_Rte_Update` and `RipT_Rte_Update_Set`

**VERIFIED** `[rip.h]`.

```
RipT_Rte_Update     : dest_net_addr, metric, update_version, dest_net_smask,
                      next_hop, route_tag
RipT_Rte_Update_Set : num_updates, update_array   (the payload of a rip_message2 packet)
```

`next_hop` is `IPC_ADDR_INVALID` when the sender itself is the next hop; `[rip.h]` marks it
"not used", and the send path only ever fills it for a RIPv2 update whose stored next hop falls
inside the outgoing interface's own address range (§10.3).

### 2.5 Route table — `RipT_Rte_Table`

**VERIFIED** `[rip.h]`.

| field | meaning |
|---|---|
| `admin` | administrative distance, from the `Administrative Weight` attribute (default 120) |
| `routeproc_id` | the unique routing-process id RIP registers with IP |
| `ptree_ptr` | the prefix tree holding the route entries |
| `convergence_handle` | handle for the convergence statistics |
| `ip_rte_table_ptr` | the IP common route table (or VRF table) this instance installs into |

### 2.6 Per-process parameters — `RipT_Process_Params`

**VERIFIED** `[rip.h] [v3.c]`. One record per routing instance; the `rip_v3` header block defines
a shorthand macro for each field, which is how the FSM refers to them.

| field | macro | source |
|---|---|---|
| `gar_coll_val` | `GAR_COLL_VAL` | `Flush` minus `Route Invalid` (§9) |
| `timeout_val` | `TIMEOUT_VAL` | `Route Invalid` |
| `update_interval` | `UPDATE_INTERVAL` | `Update Interval` |
| `acl_filter_ptr` | — | router-wide `Route Filters` |
| `clear_routes` | `CLEAR_ROUTES` | `Failure Impact` |
| `version` | `VERSION` | `Version` |
| `auto_summary` | `AUTO_SUMMARY` | `Auto Summary` |
| `silent_process` | `SILENT_PROCESS` | derived: no interface of this instance is Active |
| `compatibility` | `COMPATIBILITY` | `Send Style` |
| `first_update` | `FIRST_UPDATE` | true until the first update has been broadcast |
| `rip_rte_table` | `RIP_RTE_TABLE` | the instance's route table |
| `triggered_update_timer` | `TRIGGERED_UPDATE_TIMER` | at most one pending |
| `regular_update_timer` | `REGULAR_UPDATE_TIMER` | at most one pending |
| `rip_per_prefix_distance_array_pptr` and `_size` | — | per-prefix administrative distances |

### 2.7 Per-interface record — `RipT_Interface_Table_Elem`

**VERIFIED** `[v3.c]` (header block, and `rip_intf_table_row_read`). One element per **IP
interface-table index**, so the array is parallel to IP's interface table and includes
subinterfaces and loopbacks: the RIP interface table has exactly as many rows as IP's.

| field | type | notes |
|---|---|---|
| `rip_enabled` | `Boolean` | set when IP's `Routing Protocol(s)` for that interface contains RIP |
| `cost` | `int` | the interface `Cost` attribute; added to every metric **received** on this interface |
| `advertise_mode` | `RipT_Advertise_Mode` | per interface |
| `operational_mode` | `RipT_Operational_Mode` | Active / Listen Only / Disabled |
| `send_version` | `RipT_Version_Mode` | resolved: `Default` has already been replaced by the router `Version` |
| `rec_version` | `RipT_Version_Mode` | resolved (§14.3) |
| `triggered_mode` | `Boolean` | `Triggered Extension` |
| `filter_ptr` | `IpT_Acl_Filter_Info*` | interface filters, with the router-wide filters as fallback |

### 2.8 Event state — `RipT_Intrpt_State`

**VERIFIED** `[v3.c]`. Every self interrupt RIP schedules carries a heap record
holding a routing-instance index and a route-entry pointer. It is installed with
`op_ev_state_install` before `op_intrpt_schedule_self` and uninstalled (set to nil) straight
after, so that the next unrelated event does not inherit it. The handler reads it with
`op_intrpt_state_ptr_get` and frees it; a cancelled event's state is freed through `op_ev_state`
inside `rip_event_delete`. This is how both the routing instance and the identity of the
timing-out route reach the handler — the interrupt code only says *which kind* of timer fired,
never *which route*.

### 2.9 Root state variables worth naming

**VERIFIED** `[v3.c]` (state-variable block). Besides the tables above: `own_id` (the RIP module),
`own_node_objid`, `own_process_record_handle`, `udp_objid`, `local_port` (initialised to 520),
`command_ici_ptr` (one long-lived `udp_command_v3` ICI, reused for every send), `input_strm`,
`output_strm`, `ip_module_data_ptr` (IP's shared module data), `ip_iface_table_size`,
`gateway_status`, `sim_eff_mode`, `triggered_update_dist` (a loaded uniform distribution),
`rip_mcast_addr`, `rip_unique_proc_id`, `rip_info_ptr` (the record registered for IP),
`rip_my_params_attr_id`, `rtr_filter_objid`, `convg_handle`, `ripng_child_prohandle`,
`ripng_child_process_created`, `rip_rte_table_export_time_lptr`, and the two one-shot flags
`intf_missing_rows_flag` / `subintf_missing_rows_flag` that keep the "a row is missing from the
interface table" warning to one entry.

Three module-global (file-scope `static`) variables are shared by **all** RIP processes in the
simulation and are initialised once: `rip_sim_eff_mode_determined`, `rip_sim_eff_mode` and
`update_stop_time`. **VERIFIED** `[v3.c]`. In our port these must live on the `Network`, not in a
translation-unit global, or two networks in one test binary would interfere.

---

## 3. `rip_v3` — state table

12 states. **VERIFIED** `[v3.c]` (the FSM block read line by line; state numbers, names and the
forced/unforced kind are the generated macro arguments).

| # | state | kind |
|---|---|---|
| 0 | `init` | unforced |
| 1 | `output` | forced |
| 2 | `request` | forced |
| 3 | `init_rte_table` | forced |
| 4 | `delete` | forced |
| 5 | `wait` | unforced |
| 6 | `ExtRoute` | forced |
| 7 | `import_rte_table` | unforced |
| 8 | `node_fail_rec` | forced |
| 9 | `link_fail_rec` | forced |
| 10 | `response` | forced |
| 11 | `idle` | unforced |

Initial state is `init` (state 0). Note the capitalisation: `ExtRoute` is the only mixed-case
state name, and the state names are what a JSON FSM export must contain.

### 3.1 Transition conditions

**VERIFIED** `[v3.c]` (header block). `intrpt_type` and `intrpt_code` are local variables set in
the exit executive of the state being left; `command` and `src_port` come from the received
packet and the UDP indication ICI; `node_status_change` and `link_status_change` are computed in
the `wait` exit executive.

| macro | condition |
|---|---|
| `REQUEST` | stream interrupt, `command` == 1, and `src_port` != 521 |
| `RESPONSE` | stream interrupt, `command` == 2, and `src_port` != 521 |
| `OUTPUT_INTRPT_CODE` | `intrpt_code` is 10000 or 10001 |
| `OUTPUT_PROCESSING` | self interrupt and `OUTPUT_INTRPT_CODE` |
| `ROUTE_TIMERS` | self interrupt and **not** `OUTPUT_INTRPT_CODE` (so: any other self-interrupt code, in practice 10002) |
| `EXT_ROUTE` | process interrupt with code -100 |
| `IP_NOTIFICATION` | remote interrupt, the simulation attribute is **not** "Import", and code 0 |
| `IMPORT_TABLE` | remote interrupt, the simulation attribute **is** "Import", and code 1 |
| `NODE_FAIL_REC` | `node_status_change` is true |
| `LINK_FAIL_REC` | `link_status_change` is true |
| `NO_IPv4` | `ip_iface_table_size` == 0 |

`ROUTE_TIMERS` being the negation of the output codes rather than a test for 10002 matters: a
self interrupt with any unexpected code lands in `delete` and will dereference whatever event
state it carries. Our port should test the code explicitly and treat anything else as a model
error.

### 3.2 Transition table

**VERIFIED** `[v3.c]`. The *order* column is the evaluation order the generated code uses: the
first matching condition wins, and every transition has an empty action (RIP puts all its work in
the state executives, never on the arcs).

| from | order | condition | to | OPNET arc name |
|---|---|---|---|---|
| `init` | 0 | `IP_NOTIFICATION` | `init_rte_table` | `tr_13` |
| `init` | 1 | `IMPORT_TABLE` | `import_rte_table` | `tr_109` |
| `init` | 2 | default | `init` | `tr_124` |
| `output` | — | forced, unconditional | `wait` | `tr_22` |
| `request` | — | forced, unconditional | `wait` | `tr_26` |
| `init_rte_table` | 0 | `!NO_IPv4` | `wait` | `tr_20` |
| `init_rte_table` | 1 | `NO_IPv4` | `idle` | `tr_19` |
| `delete` | — | forced, unconditional | `wait` | `tr_28` |
| `wait` | 0 | `OUTPUT_PROCESSING` | `output` | `tr_21` |
| `wait` | 1 | `REQUEST` | `request` | `tr_25` |
| `wait` | 2 | `ROUTE_TIMERS` | `delete` | `tr_27` |
| `wait` | 3 | `EXT_ROUTE` | `ExtRoute` | `tr_88` |
| `wait` | 4 | `NODE_FAIL_REC` | `node_fail_rec` | `tr_113` |
| `wait` | 5 | `LINK_FAIL_REC` | `link_fail_rec` | `tr_121` |
| `wait` | 6 | `RESPONSE` | `response` | `tr_23` |
| `wait` | 7 | default | `wait` | `tr_117` |
| `ExtRoute` | — | forced, unconditional | `wait` | `tr_89` |
| `import_rte_table` | — | **no transition at all** | — | — |
| `node_fail_rec` | — | forced, unconditional | `wait` | `tr_115` |
| `link_fail_rec` | — | forced, unconditional | `wait` | `tr_122` |
| `response` | — | forced, unconditional | `wait` | `tr_24` |
| `idle` | — | forced, unconditional | `idle` | `tr_125` |

Two things to copy exactly:

- `import_rte_table` is generated with a *missing transition*: once RIP enters it, every later
  interrupt re-runs its exit executive (which is empty) and the generated code reports a missing
  transition. In practice the state is terminal. **VERIFIED** `[v3.c]`.
- `OUTPUT_PROCESSING` is tested **before** `RESPONSE`, and `ROUTE_TIMERS` before `EXT_ROUTE`. The
  order is observable whenever a single event could satisfy two conditions; it cannot here,
  because the interrupt types are disjoint, but the FSM export must still carry the order.

---

## 4. `rip_v3` — what each executive does

All **VERIFIED** `[v3.c]` unless marked otherwise.

### 4.1 `init` enter

1. `rip_sv_init(OPC_INTRPT_BEGSIM)` — the begin-simulation half of initialisation (§4.2).
2. Read the simulation attribute `IP Routing Table Export/Import` into the **shared global**
   `routing_table_import_export_flag`, but only if it is still the sentinel -1 ("not determined"),
   so the attribute is fetched once per simulation. If the attribute does not exist, the flag
   becomes 0 ("not used").
3. Disable failure and recovery interrupts (`op_intrpt_disable` for `OPC_INTRPT_FAIL` and
   `OPC_INTRPT_RECOVER`, both with the "discard pending" argument false).

Then the state blocks.

### 4.2 `rip_sv_init`

Two halves, selected by the interrupt type argument.

**Begin-simulation half** (`OPC_INTRPT_BEGSIM`):

- store `own_id` (`op_id_self`), `own_node_objid` (`op_topo_parent`), the own prohandle;
- register with the convergence-statistics package under protocol RIP, with the local statistic
  names `RIP.Router Convergence Duration` and `RIP.Router Convergence Activity` and the parent
  (global) names `RIP.Network Convergence Duration (sec)` and `RIP.Network Convergence Activity`;
- build `rip_unique_proc_id` from the dynamic-protocol id for RIP and the "no multiple processes"
  marker — i.e. **RIP cannot have two processes in one node**, and the model says so explicitly
  when it skips RIP in its own redistribution loop (§12.1);
- read its own `process model` attribute and register in the model-wide process registry with
  the registry attribute `protocol` set to `rip`;
- clear `intf_missing_rows_flag`;
- register the six statistics of §15.1;
- load the triggered-update distribution: **uniform(1.0, 5.0)**;
- set `local_port` to 520;
- create the multicast address object for 224.0.0.9.

**Later half** (any other interrupt type, i.e. the IP notification):

- get IP's shared module data through the registry (`protocol` == `"ip"`, exactly one match);
- discover the UDP module and the two stream indices (§1).

### 4.3 `init` exit

1. `intrpt_type = op_intrpt_type()`.
2. If the interrupt is neither a failure nor a recovery: read `intrpt_code`, initialise the
   notification log (§16), run the later half of `rip_sv_init`, and — unless this is the
   table-import notification — determine the simulation-efficiency mode (§4.4).

A failure or recovery that arrives while still in `init` therefore leaves `intrpt_type` and
`intrpt_code` set but skips all initialisation; the transition conditions then all fail and the
default arc returns to `init`.

### 4.4 `rip_sim_eff_mode_determine`

Runs its body once per simulation (guarded by the shared `rip_sim_eff_mode_determined` flag) and
afterwards just returns the cached mode.

- read the simulation attribute `RIP Sim Efficiency`; 0 means disabled, anything else enabled;
- when enabled, read the simulation attribute `RIP Stop Time` into the shared `update_stop_time`;
- register the print procedure for the packet field `routing information` of format
  `rip_message2` (cosmetic; our port can ignore it).

### 4.5 `init_rte_table` enter

Calls `rip_init_rte_table` (§4.6), then **enables** the failure and recovery interrupts.

### 4.6 `rip_init_rte_table` — the whole of initialisation

Pseudocode in our own words:

```
rip_init_ip_attrs_get() ->
    find the single process with registry protocol "ip"
      (zero or several: write log, end simulation)
    ip_module_data_ptr = its registry attribute "module data"
    gateway      = its registry attribute "gateway node" == "gateway"
    passive_rip  = IP module state variable "passive_rip"
    gateway_status = gateway or passive_rip

if not gateway_status:                     # a plain host that is not passive-RIP
    skip everything below except the UDP port creation and the OT export check
else:
    ip_iface_table_size = number of IP interfaces
    if ip_iface_table_size == 0: return    # -> NO_IPv4 -> state idle

    rip_process_info_read()                # §4.7: attributes, timers, route tables
    allocate the RIP interface table, one row per IP interface

    if not passive_rip:
        build the name -> attribute-row lookup table from "RIP Parameters"
          (covers Interface Information, Loopback Interfaces, Tunnel Interfaces)
    else:
        no lookup table at all; every row read below takes the "missing row" path

    for i in 0 .. ip_iface_table_size-1:
        if i is a physical interface: clear subintf_missing_rows_flag
        row = lookup(i) or INVALID
        if IP's Routing Protocol(s) for interface i contains RIP:
            current_routing_instance = instance of interface i (global if none)
            if no RIP process for that instance: continue
            mark the instance valid; num_rip_enabled_interfaces += 1
            if interface i is a loopback:
                operational_mode = Listen Only
                rec_version      = router Version
            else:
                rip_intf_table_row_read(i, row, passive_rip)     # §4.8
                if router Version == RIPv2 and rec_version != RIPv1:
                    register 224.0.0.9 on interface i for port 520
                    enable multicast on interface i
            rip_enabled = true
            add a metric-0 route for the interface's primary address range
            add a metric-0 route for every secondary address range
        else:
            operational_mode = Disabled

    destroy the lookup table
    register for IP: a record holding process_params_array and the callback
      rip_route_install, under the registry attribute "routing information"

if num_rip_enabled_interfaces > 0:
    for every routing instance:
        if the instance has no RIP interface: destroy its process params
        if no RIP process for the instance: continue
        install this routing process in the IP common route table
        mark RIP as initialised in the table's protocols-init mask
        schedule the first regular update at the instance's absolute start time
        if SILENT_PROCESS still enabled and not passive_rip: write the silent log
    if simulation efficiency is enabled: write the efficiency log

create the UDP receive port for port 520       # §5.3
    on any status other than SUCCESS: write a log entry and end the simulation
check whether the RIP routing table is configured for OT export (§15.3)
```

Points an implementer will trip over:

- The connected routes are added with metric 0 **before** any attribute-driven filtering, and
  with `permanent` false. A metric-0 entry gets no timers at all (its timer handle is killed), and
  it is never aged. **VERIFIED** `[v3.c]` (`rip_rte_new_entry_add`).
- The route for the primary address uses IP's network address for the interface and the
  interface's own address as the next hop; for a secondary address the network address is computed
  by masking. So a connected route's next hop is a *local* address, which is what makes
  `rip_rte_entry_is_directly_connected` (metric 0 and next hop valid) work.
- A non-gateway node that is not passive-RIP still creates the UDP port and still answers the
  OT-export check, but has no route table, no interface table and no timers. Its `response`
  executive destroys every packet it receives (§11.1).
- The first regular update is scheduled at an **absolute** simulation time (the start-time
  outcome), not at "now plus start time".

### 4.7 `rip_process_info_read` — attribute parsing

```
rip_rte_process_params_alloc()        # size = num_VRFs + 1; global instance last
allocate a parallel array of start times
rip_my_params_attr_id = child 0 of the module attribute "RIP Parameters"
procs = children of rip_my_params_attr_id's "Process Parameters"
for each proc row:
    name = row's "Routing Instance / VRF Name"
    if name == "Global": instance = global index; table = IP common route table
    else:                instance = VRF index;   table = that VRF's route table
         (unknown name: write the "routing instance not found" log, skip the row)
    if an instance record already exists: write the "duplicate instance" log, skip
    params = child 0 of the row's own "Process Parameters"
    allocate the instance record

    start = outcome of the distribution parsed from params' "Start Time" string
    if start <= 0: write the negative-start-time log and use 5.0
    start_time[instance] = start

    CLEAR_ROUTES  = params' "Failure Impact"   (toggle)
    VERSION       = params' "Version"          (int32)
    AUTO_SUMMARY  = params' "Auto Summary"     (toggle)
    COMPATIBILITY = params' "Send Style"       (int32)
    if VERSION == RIPv1 and AUTO_SUMMARY == false: write the auto-summary log

    timers = child 0 of params' "Timers"
    UPDATE_INTERVAL = timers' "Update Interval"
    if simulation efficiency enabled:
        TIMEOUT_VAL = GAR_COLL_VAL = 1e100
        if UPDATE_INTERVAL >= update_stop_time:
            new_stop = UPDATE_INTERVAL * 2 + 5.0
            write the stop-time log; update_stop_time = new_stop
    else:
        TIMEOUT_VAL  = timers' "Route Invalid"
        flush        = timers' "Flush"
        GAR_COLL_VAL = flush - TIMEOUT_VAL
        if GAR_COLL_VAL < 0:
            GAR_COLL_VAL = 0
            schedule (once per simulation) the small-flush-timer log call at now
            add this node to that log message

    admin = params' "Administrative Weight"
    per-prefix admin weights parsed from params (IP support package)
    RIP_RTE_TABLE = new route table (prefix tree depth 32, admin, table)
    rip_redist_init(params, table, RIP_RTE_TABLE)              # §12.1
    rtr_filter_objid = params' "Route Filters"
    acl_filter_ptr   = filters read from it
    FIRST_UPDATE   = true
    SILENT_PROCESS = enabled          # cleared by the first Active interface
```

**VERIFIED** `[v3.c]`. Note the three ordering facts: timers are read *after* the efficiency mode
is known; `GAR_COLL_VAL` is a **difference**, not an attribute; and `SILENT_PROCESS` starts
*enabled* and is only cleared while reading interface rows, so a process with no interface rows at
all stays silent.

### 4.8 `rip_intf_table_row_read`

Two paths.

**No row for this interface** (the attribute row is missing, or the node is passive-RIP and has no
`RIP Parameters` attribute at all): the defaults below are applied, and — only when the node is
*not* passive-RIP — one warning is written per node for physical interfaces
(`rip_intf_table_attr_log_write`) and one per physical interface for subinterfaces
(`rip_subintf_table_attr_log_write`).

| field | value on the missing-row path |
|---|---|
| `cost` | 1 |
| `advertise_mode` | `RipC_Split_Horizon_With_Poison_Reverse` |
| `operational_mode` | `RipC_Mode_Active`, and `SILENT_PROCESS` is cleared |
| `send_version` | the router `Version` |
| `rec_version` | `RipC_RIPv1_2` if the router `Version` is RIPv1, else `RipC_RIPv2` |
| `triggered_mode` | false |
| `filter_ptr` | the router-wide filters |

**VERIFIED** `[v3.c]`. The consequence is important and easy to miss: a **passive-RIP host sends
updates**. Every one of its interfaces takes the missing-row path, which marks the interface
Active and clears `SILENT_PROCESS`; only the log messages are suppressed. **VERIFIED** `[v3.c]`
(the guard on the log calls is the passive flag, not the mode assignment); not confirmed in a live
run — see §21.

**Row present**: read `Cost`, `Advertisement Mode`, `Send Version`, `Receive Version`,
`Triggered Extension`, `Silent Mode`, `Route Filters`, then

- `Send Version` == `Default` becomes the router `Version`;
- `Receive Version` == `Default` becomes `RipC_RIPv1_2` when the router `Version` is RIPv1 and
  `RipC_RIPv2` when it is RIPv2 (there is no third case; a router `Version` outside {1,2} leaves
  `rec_version` at the raw `Default` value 4, which then matches none of the receive filters in
  §11.3 and therefore accepts everything);
- `Silent Mode` false gives `RipC_Mode_Active` and clears `SILENT_PROCESS`; true gives
  `RipC_Mode_Listen_Only` and leaves `SILENT_PROCESS` alone;
- the interface filters are read with the router-wide filters as the fallback;
- finally, if IP reports the interface's status as *unconnected*, the mode is overridden to
  `RipC_Mode_Disabled` and the triggered mode is cleared. The interface's connected route is still
  in the RIP table; it is simply never advertised from. This is the model's "passive interface".

### 4.9 `init_rte_table` exit

If IP reports IPv6 active on the node: create the child process `rip_ng`, set
`ripng_child_process_created`, and invoke the child once with no argument. **VERIFIED** `[v3.c]`.

### 4.10 `wait` enter

Sets `current_routing_instance` to -1000 and blocks. That is the whole body.

### 4.11 `wait` exit — the event demultiplexer

```
intrpt_type = op_intrpt_type(); intrpt_code = op_intrpt_code()

if stream interrupt:
    pkptr = rip_receive(&src_port, &src_addr)      # §11.1
    command = pkptr's "command" field
    if src_port == 521: op_pro_invoke(ripng_child, pkptr)   # hand to RIPng

node_status_change = false; link_status_change = false

if failure or recovery interrupt:
    if a RIPng child exists: invoke it with no argument
    obj = op_intrpt_source()
    if op_id_to_type(obj) == duplex link:
        for i in 0 .. ip_iface_table_size-1:
            if interface i is physical and its connected link objid == obj:
                if RIP is enabled on i or on any of its subinterfaces:
                    intf_index = i; link_status_change = true
                break                      # at most one interface can match
    else if obj == own node:
        node_status_change = true
```

**VERIFIED** `[v3.c]`. Note that the packet is read off the stream here, in the exit executive,
not in `response`; `response` only sees the already-dequeued `pkptr`. Note also that a RIPng
packet is handed to the child **and** `command` has already been read from it, so the pointer is
dead afterwards — but the `src_port != 521` term in `REQUEST`/`RESPONSE` keeps the FSM away from
it.

### 4.12 `output` enter

```
update_type = op_intrpt_code()                      # 10000 or 10001
state = op_intrpt_state_ptr_get()
current_routing_instance = state->routing_instance
free(state)

rip_rte_message_broadcast(RIP_RTE_TABLE, update_type)        # §10

if update_type == RIPC_REGULAR_ROUTE_UPDATE:
    if a triggered update is pending: cancel it
    rip_regular_update_schedule()                   # §9.1
```

**VERIFIED** `[v3.c]`. A regular update therefore **absorbs** a pending triggered update, and a
triggered update does **not** reschedule the regular one.

### 4.13 `request` enter

Empty. A received Request is counted in the traffic statistics by `rip_receive` and then neither
answered nor destroyed. **VERIFIED** `[v3.c]` (the state body contains only a comment). For our
port: destroy the packet and count it, and note the deviation (§18.2).

### 4.14 `delete` enter — timer expiry

```
state = op_intrpt_state_ptr_get()
current_routing_instance = state->routing_instance
entry = state->rte_entry_ptr
free(state)

if entry->permanent: return          # triggered-extension routes never age

if entry->garbage_collection_started:
    write the flush-timer log for this entry
    delete the IP common-route-table entry (dest, mask, rip proc id)
    delete the RIP entry (which frees it)
else:
    rip_rte_deletion_process_start(table, entry)     # §9.3
    rip_triggered_update_schedule()
    write the route-invalid-timer log for this entry
```

**VERIFIED** `[v3.c]`.

### 4.15 `ExtRoute` enter

See §12.2.

### 4.16 `import_rte_table` enter

Disables the failure and recovery interrupts and blocks forever. RIP does nothing when the
routing table is imported from a file rather than computed. **VERIFIED** `[v3.c]`.

### 4.17 `node_fail_rec` and `link_fail_rec` enter

See §13.

### 4.18 `response` enter

See §11.

### 4.19 `idle` enter and exit

`idle` is where a node with no IPv4 interfaces (but possibly with IPv6) parks. Its enter executive
is empty. Its exit executive reads the interrupt type and, for a stream interrupt, dequeues the
packet, reads `command`, and hands the packet to the RIPng child when it came from port 521; for a
failure or recovery interrupt it invokes the RIPng child. Anything else is dropped. The single
default arc returns to `idle`. **VERIFIED** `[v3.c]`.

A RIP packet that reaches a node parked in `idle` is dequeued and leaked (it is neither processed
nor destroyed). **VERIFIED** `[v3.c]`; our port should destroy it.
