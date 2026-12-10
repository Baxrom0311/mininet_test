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
| `[ipc.h]` | `include/ip_cmn_rte_table.h`, `include/ip_rte_v4.h`, `include/udp_api.h`, `include/ip_rte_support.h` | greped for the constants quoted |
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
| `UDPC_STRM_INDEX_UNSPEC` | **0** | `[ipc.h]` | "no stream index"; because this is 0 and not -1, an `udp_command_v3` ICI left at its own default already means *unspecified*, which is what makes §5.3's stream discovery run for RIP |
| `IpC_Use_Igp_Metric` / `IpC_Use_Redist_Protocol_Metric` / `IpC_Invalid_Metric` | -2 / -3 / -7 | `[ipc.h]` (`ip_rte_support.h`, enum of default-metric codes) | redistribution-metric sentinels (§12.2); the same enum also has -4 "use the native metric", -5 "use the interface's metric" and -6 "no default metric", which RIP never tests |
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
(in declaration order)

| field | type | meaning |
|---|---|---|
| `intf_rcvd` | `int` | index into IP's interface table of the interface the update came in on; also the outgoing interface for the route |
| `intf_name` | `char*` | that interface's full name (a borrowed pointer into IP's interface record, never owned) |
| `dest_net_addr` | `IpT_Address` | destination network address |
| `next_addr` | `IpT_Address` | next hop; `IPC_ADDR_INVALID` marks a redistributed route |
| `metric` | `int` | 0..16, 16 = unreachable |
| `route_change_flag` | `Boolean` | include this entry in the next triggered update |
| `garbage_collection_started` | `Boolean` | the flush timer is running, the route is already poisoned |
| `timer` | `Evhandle` | the one timer handle; it is **either** the route-invalid timer **or** the flush timer, never both |
| `dest_net_smask` | `IpT_Address` | destination mask |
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
`intf_missing_rows_flag` / `subintf_missing_rows_flag`, which keep the missing-interface-row
warning of §4.8 down to one log entry.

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

- get IP's shared module data with `ip_support_module_data_get(own_node_objid)` — **not** through
  the process registry; the registry lookup for `protocol == "ip"` happens later, in
  `rip_init_ip_attrs_get` (§4.6), which overwrites the same state variable with the pointer the
  registry hands back;
- discover the UDP module through the registry (`protocol == "udp"`); zero or more than one match
  writes the UDP/Neighbor Modules log and ends the simulation;
- resolve the two stream indices between the RIP and UDP modules (§1).

### 4.3 `init` exit

1. `intrpt_type = op_intrpt_type()`.
2. If the interrupt is neither a failure nor a recovery: read `intrpt_code`, initialise the
   notification log (§16), run the later half of `rip_sv_init`, and — unless this is the
   table-import notification — determine the simulation-efficiency mode (§4.4).

A failure or recovery that arrives while still in `init` therefore sets `intrpt_type` but leaves
`intrpt_code` at the temp-variable initial value **-99**, and skips all initialisation; the
transition conditions then all fail and the default arc returns to `init`. (Both locals are
declared in the FSM's temporary-variable block with the initialiser -99, so they are re-set on
every invocation and never carry a value across events.)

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
        build the name -> attribute-row lookup table by walking the interface tables
          under "RIP Parameters" (IP's generic builder, shared by every routing
          protocol; for RIP the tables it finds are Interface Information,
          Subinterface Information, Aggregate Interfaces and Tunnel Interfaces -
          RIP's attribute tree has no loopback table, §14.1)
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
                # no attribute row is read at all for a loopback, so the rest of the
                # row stays at the zeroes op_prg_mem_alloc left: cost 0,
                # advertise_mode RipC_Actual, send_version RipC_None,
                # triggered_mode false, filter_ptr nil. send_version None is why a
                # loopback never sources a message even though the table is scanned.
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
        register this routing process with the instance's IP common route table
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
  OT-export check, but has no route table, no interface table and no timers. It also reaches the
  two `op_prg_mem_free` calls at the end of the function with pointers that were never assigned,
  because both arrays are allocated only inside the gateway branch — see §18.12j.
- **And it ends up in `idle`, not `wait`.** `ip_iface_table_size` is assigned in exactly one place
  in the whole process — inside the gateway branch — so on a non-gateway it keeps the zero the
  state block was allocated with, `NO_IPv4` is true, and `init_rte_table` transitions to `idle`.
  Two consequences: the `gateway_status == false` arm of the `response` executive (§11.2) is
  **dead code**, because `response` is only reachable from `wait`; and because the node *does*
  have a UDP receive port on 520, RIP datagrams really do arrive and really are leaked by the
  `idle` exit executive (§4.19, §18.12h). **VERIFIED** `[v3.c]` (the single assignment, and the
  `NO_IPv4` arc of `init_rte_table`).
- A **gateway** whose IP interface table is empty returns from `rip_init_rte_table` *before* the
  UDP port is created, so that node has no port 520 at all and UDP discards anything addressed to
  it with the UDP/Packet Drop log. It also reaches `idle`. The only datagram that can reach RIP on
  such a node is a RIPng one, because the child `rip_ng` created in the `init_rte_table` exit
  executive binds port 521 from the same module and therefore on the same stream (§17).
  **VERIFIED** `[v3.c]`.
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
    if the RIPng-child-created flag is set: invoke the child with no argument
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
it. The stream branch hands the packet to the child **without** testing the
`ripng_child_process_created` flag (only the failure branch tests it), so a datagram that arrives
from source port 521 on a node that never created a RIPng child invokes an uninitialised process
handle; our port must test the flag on both paths (§18.12k).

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

A packet that reaches a node parked in `idle` from any source port other than 521 is dequeued,
counted by `rip_receive`, and then leaked: it is neither processed nor destroyed.
**VERIFIED** `[v3.c]`; our port should destroy it. This is reachable — it is what happens to every
RIP update sent to a non-gateway, non-passive-RIP node, which has a port-520 TCB but parks in
`idle` (§4.6).

---

## 5. `rip_udp_v3` — state table and the UDP binding

5 states. **VERIFIED** `[udp.c]` (FSM block read in full).

| # | state | kind |
|---|---|---|
| 0 | `init` | unforced |
| 1 | `idle` | unforced |
| 2 | `CREATE` | forced |
| 3 | `SEND` | forced |
| 4 | `ARRIVE` | forced |

Conditions **VERIFIED** `[udp.c]`:

| macro | condition |
|---|---|
| `CREATE` | remote interrupt with code 1 (`UDPC_COMMAND_CREATE_PORT`) |
| `SEND` | stream interrupt on any stream **other than** `input_strm` (i.e. from a higher layer) |
| `DGRAM_ARRIVAL` | stream interrupt on `input_strm` (i.e. from `ip_encap`) |

| from | order | condition | to | arc |
|---|---|---|---|---|
| `init` | — | forced, unconditional | `idle` | `tr_1` |
| `idle` | 0 | `CREATE` | `CREATE` | `tr_4` |
| `idle` | 1 | `SEND` | `SEND` | `tr_6` |
| `idle` | 2 | `DGRAM_ARRIVAL` | `ARRIVE` | `tr_16` |
| `CREATE` | — | forced, unconditional | `idle` | `tr_5` |
| `SEND` | — | forced, unconditional | `idle` | `tr_7` |
| `ARRIVE` | — | forced, unconditional | `idle` | `tr_17` |

There is **no default arc out of `idle`**: an interrupt that is neither of the three (a self
interrupt, a failure) reports a missing transition. **VERIFIED** `[udp.c]`.

### 5.1 `init` enter and exit

Enter: initialise the notification log; create the TCB list; create and keep three ICIs
(`inet_encap_req` for the network side, `udp_command_v3` and `udp_command_inet` for the
application side); set the next free dynamically assigned port to **255**; store own module, node
and prohandle; read own `process model`; register in the process registry with registry attribute
`protocol` = `udp`; register the higher-layer protocol label `udp` with IP's protocol number for
UDP; initialise the LAN-model fields; schedule a self interrupt at the current time with code 0
(so that `ip_encap` has registered by the time the exit executive runs); register the four UDP
statistics of §15.2; set the ICI print procedure for the `rem_addr` field of `udp_command_inet`.

Exit: discover the `ip_encap` module through the registry and resolve `input_strm` /
`output_strm`. **VERIFIED** `[udp.c]`.

### 5.2 `idle` exit

Read the ODB trace flag, the interrupt type, then either the stream index (for a stream
interrupt) or the interrupt code, and take a handle on the installed ICI. **VERIFIED** `[udp.c]`.

### 5.3 `CREATE` — how RIP binds port 520

RIP side (`rip_create_udp_rcv_port`, **VERIFIED** `[v3.c]`):

```
command_ici_ptr = op_ici_create("udp_command_v3")
set its "local_port" = 520
op_ici_install(command_ici_ptr)
op_intrpt_force_remote(UDPC_COMMAND_CREATE_PORT, udp_objid)   # synchronous
status = command_ici_ptr's "status"      # written by UDP during the forced interrupt
```

Two details our port must reproduce: the ICI is created **once** and then reused for the whole
simulation (every send overwrites its fields), and the status comes back *through the same ICI*
because `op_intrpt_force_remote` runs the UDP process nested inside RIP's event.

UDP side (**VERIFIED** `[udp.c]`): read `strm_index`, `local_port` and `inet_support` from the
ICI, then

```
if a TCB with that local_port already exists:
    write the "local port already taken" log; status = UDPC_IND_EADDRINUSE
else:
    if local_port == UDPC_PORT_UNSPEC (-1):
        walk the free-port counter until an unused port is found
    if strm_index == UDPC_STRM_INDEX_UNSPEC (0):
        find the stream object from this UDP module to the interrupt's source module
        if there is none: write the UDP/Neighbor Modules log and end the simulation
        strm_index = that stream's "src stream" index, and write it back into the ICI
    allocate a TCB { application module objid, strm_index, local_port, inet form }
    append it to the TCB list
    status = UDPC_IND_SUCCESS
then, on a LAN node and only for a local port other than 520, register the
     connection in the LAN model's transport table
```

Two consequences specific to RIP:

- **RIP never writes `strm_index` on CREATE_PORT**, and `UDPC_STRM_INDEX_UNSPEC` is **0**, which is
  also the ICI's own default for that field. So RIP always takes the discovery branch: UDP looks up
  the stream from itself back to the RIP module, reads that stream's source index, stores it in the
  TCB and writes it into the ICI. That index — not a constant, and not anything RIP chose — is the
  stream every RIP datagram is later delivered on. Our port must reproduce the discovery, because
  RIP has no other way of telling UDP where to deliver (§19.4). **VERIFIED** `[v3.c] [udp.c]
  [ipc.h]`.
- RIP's `inet_support` is never set either, so it stays at the ICI default 0 and RIP is served with
  `udp_command_v3` (IPv4 `IpT_Address` form) everywhere. **VERIFIED** `[ici] [udp.c]`.

The LAN branch is skipped for RIP exactly because its port is 520. **VERIFIED** `[udp.c]`.

### 5.4 `SEND`

```
pk = op_pk_get(intrpt_strm)
payload_bits = op_pk_total_size_get(pk)
if payload_bits > UDPC_MAX_PAYLOAD (524216):          # the test is "<=" to accept
    write the "payload too large" log; destroy pk; return   # exactly 524216

read "inet_support" from the application ICI first, then
    rem_addr, src_addr        (IpT_Address, converted to InetT_Address)
    rem_port, local_port, local_minor_port
    connection_class, "Type of Service", src_mac_addr, "routing instance", strm_index
dgram = op_pk_create_fmt("udp_dgram_v2")
dgram's "data"   = pk
fields           = fresh UdpT_Dgram_Fields with
                     src_port = local_port, src_minor_port = local_minor_port,
                     dest_port = rem_port, length = 8 + payload_bits/8
                   (checksum is NOT written here; it keeps the 0 the
                    constructor left, and src_minor_port is the only member
                    the constructor does not initialise - see §6.3)
dgram's "fields" = fields
write UDP.Traffic Sent (Packets/Sec) = 1, then 0
write UDP.Traffic Sent (Bytes/Sec)   = fields.length, then 0
fill the inet_encap_req ICI: dest_addr, src_addr, connection_class, Type of Service,
                             src_mac_addr, and vrf_index when the instance is not -1
if rem_port in {520, 521, 1985, 698} and rem_addr is multicast:
    set multicast_major_port = strm_index, multicast_minor_port = local_minor_port
else if rem_port == 546:
    set out_intf_index = strm_index
op_ici_install(inet ici); op_pk_send_forced(dgram, output_strm)
```

**VERIFIED** `[udp.c]`. The multicast-port branch is exactly why RIP puts the outgoing interface
index into the `strm_index` field of the command ICI (§7.1): for a RIPv2 multicast to 224.0.0.9 it
is the only way to tell IP which interface to transmit on.

### 5.5 `ARRIVE`

```
pk   = op_pk_get(input_strm)
bits = op_pk_total_size_get(pk)
write UDP.Traffic Received (Packets/Sec) = 1, then 0
write UDP.Traffic Received (Bytes/Sec)   = bits/8, then 0
destroy the ICI's dest_addr (unused); take src_addr, Type of Service,
     "interface_received", "incoming_intf_index"; destroy the network ICI
fields    = read-only access to the datagram's "fields"
rem_port  = fields.src_port ; local_port = fields.dest_port
tcb = TCB with that local port
if none:
    write the "datagram discarded" log; destroy pk; free the addresses
else:
    app ici = udp_command_inet if tcb wants inet form, else udp_command_v3
    set rem_addr, "interface received", "Type of Service", rem_port,
        local_port, incoming_intf_index
    op_ici_install(app ici)
    op_pk_send_forced(datagram's "data", tcb->strm_index)
    destroy the UDP header packet
```

**VERIFIED** `[udp.c]`. Note the field name asymmetry that will bite a port: the *network* ICI
field is `interface_received` (underscore) while the *application* ICI field is
`interface received` (space). Both names appear in `[udp.c]`; the application-side name matches
`[ici]`.

---

## 6. Packet formats

### 6.1 `rip_message2`

**VERIFIED** `[pk]` — three fields, decoded from the binary format file; the bit sizes are the
strings `8`, `24` and `0` in the size slot of each field record.

| # | field | OPNET type | size (bits) | default | written by |
|---|---|---|---|---|---|
| 0 | `command` | integer | 8 | unset | `rip_rte_message_create` always writes 2 (Response) |
| 1 | `header` | information | 24 | set | **never written by any RIP code** |
| 2 | `routing information` | structure | 0 | unset | the `RipT_Rte_Update_Set` for the message |

Message size: the three declared fields total **32 bits = 4 bytes**, and the payload is charged
separately by `op_pk_bulk_size_set(pk, n * 160)` where `n` is the number of route entries actually
placed in the message. A RIP response with `n` entries is therefore **4 + 20n bytes** on the wire.
**VERIFIED** `[v3.c] [pk]`. The receive path inverts exactly this:
`n = (total_bytes - 4) / 20`, integer division. **VERIFIED** `[v3.c]` (`response` enter).

The 24-bit `header` field is the model's stand-in for the RFC's version byte plus the two unused
bytes. It is never written and never read, so **the version is not on the wire**: it travels in
the `update_version` member of every route entry (§6.2). An implementation must keep the
`header` field so that the sizes match, and must carry the version per entry.

### 6.2 Route entry (`RipT_Rte_Update`), as modelled

Each entry is charged 160 bits (20 bytes), which is exactly the RFC 2453 route-table-entry size,
but the members are carried as a C structure rather than bit-encoded. **VERIFIED** `[rip.h] [v3.c]`.

| member | type | role | RFC 2453 counterpart |
|---|---|---|---|
| `dest_net_addr` | `IpT_Address` | destination network | IP Address, bytes 4..7 |
| `dest_net_smask` | `IpT_Address` | mask; 0.0.0.0 for a RIPv1 entry | Subnet Mask, bytes 8..11 |
| `next_hop` | `IpT_Address` | next hop, or `IPC_ADDR_INVALID` for "use the sender" | Next Hop, bytes 12..15 |
| `metric` | `int` | 0..16 | Metric, bytes 16..19 |
| `route_tag` | `int` | 0 for RIPv1, 1 for RIPv2 (§18.6) | Route Tag, bytes 2..3 |
| `update_version` | `int` | 1 or 2 — **not an RFC field** | (the header's version byte) |

What the RFC has and the model does **not**: the Address Family Identifier (bytes 0..1 of each
entry), and therefore the AFI value 0xFFFF that marks a RIPv2 authentication entry. **VERIFIED**
by absence in `[rip.h] [pk] [v3.c]`.

For an implementation that wants a byte-exact wire format while keeping OPNET's sizes, the mapping
is: header = command(1) + version(1) + unused(2); entry = AFI(2) + route tag(2) + address(4) +
mask(4) + next hop(4) + metric(4). That reproduces 4 + 20n bytes with every field in its RFC
place; set AFI to 2 (IP) and version to `update_version`. **UNVERIFIED** (`inferred`: the model
does not encode AFI or version at all, so this is our choice, not OPNET's).

Two slots of that mapping follow the **RFC**, not the reference's in-memory values, because the
reference has no wire format to be faithful to (§18.12n):

- **Next Hop** carries RFC 2453 §4.1's 0.0.0.0 sentinel ("routing should be via the originator of
  this advertisement") where the structure holds `IPC_ADDR_INVALID` (254.254.254.254, which is a
  perfectly ordinary unicast address on the wire). The codec translates in both directions, so the
  sentinel stays `IPC_ADDR_INVALID` everywhere inside the model, the round trip is exact, and the
  blob is decodable by something that is not this simulator;
- **Metric** is range-checked on decode to 0..16, and an entry outside it is dropped. RFC 2453
  §3.9.2 floors a received metric at 1; the reference advertises 0 for a directly connected route,
  so 0 is accepted as well. This is the check that keeps the metric arithmetic of §8.2 inside the
  protocol's range whatever a neighbour sends.

### 6.3 `udp_dgram_v2`

**VERIFIED** `[pk] [dgram.c]`.

| # | field | OPNET type | size (bits) |
|---|---|---|---|
| 0 | `fields` | structure | 64 |
| 1 | `data` | packet | inherited |

`UdpT_Dgram_Fields` = `{ src_port, src_minor_port, dest_port, length, checksum }`, all `int`, in
that declaration order. The constructor sets `src_port` = `dest_port` = **-1** and
`length` = `checksum` = **0** and leaves **`src_minor_port` uninitialised**; because the record
comes out of a pooled memory object (block size 1000 records), a fresh header can start with
whatever the previous occupant of that slot left in that member. `rip_udp_v3` always overwrites
`src_minor_port` on send from the ICI's `local_minor_port`, which RIP never writes, so for RIP the
value is the ICI default. `length` is written as **8 + payload bytes**, i.e. the RFC length
including the header; `checksum` is never computed anywhere. So the UDP header costs exactly 8
bytes and the source minor port is an OPNET extension with no wire counterpart. The print
procedure for the `fields` structure is registered by the datagram support package the first time
a header is created, not by `rip_udp_v3`. **VERIFIED** `[dgram.c] [udp.c] [pk]`.

The packet format file's own description of the structure lists only four members (it predates
`src_minor_port`), which is one more sign that the extracted files are not all from one revision
(§21.11). **VERIFIED** `[pk]`.

A RIP response with `n` entries therefore costs `8 + 4 + 20n` bytes of UDP datagram, and
`28 + 20n` bytes of IP datagram with a 20-byte IPv4 header.

### 6.4 `ripng_message2`

Same three fields as `rip_message2` with the same stale structure comment; the per-entry structure
is RIPng's (`[ng.h]`). Out of scope here (§17). **VERIFIED** `[pk]`.

---

## 7. ICIs

### 7.1 `udp_command_v3` — RIP to UDP and UDP to RIP

**VERIFIED** `[ici]` for the names, types and defaults; **VERIFIED** `[v3.c] [udp.c]` for who
writes what.

| field | type | default | used by RIP as |
|---|---|---|---|
| `strm_index` | integer | 0 | **the outgoing IP interface index** on a send. On CREATE_PORT RIP leaves it at the default 0, which equals `UDPC_STRM_INDEX_UNSPEC`, so UDP discovers the application's receive stream itself and writes the index back into this field (§5.3) |
| `rem_addr` | integer | (none) | destination: 224.0.0.9 or the subnet broadcast address |
| `rem_port` | integer | -1 | 520 |
| `local_port` | integer | -1 | 520 |
| `status` | integer | 0 | written by UDP, read by RIP after the forced interrupt |
| `connection_class` | integer | 0 | RIP writes 1 |
| `Type of Service` | integer | 0 | never written by RIP |
| `interface received` | integer | (none) | written by UDP on delivery; RIP ignores it |
| `local_minor_port` | integer | (none) | never written by RIP |
| `src_addr` | integer | -16843010 | the outgoing interface's address (primary or secondary) |
| `inet_support` | integer | 0 | never written by RIP, so RIP always gets the IPv4 form |
| `src_mac_addr` | integer | -1 | never written by RIP |
| `incoming_intf_index` | integer | (none) | written by UDP; RIP ignores it |
| `routing instance` | integer | -1 | the VRF index of the outgoing interface |

The default -16843010 for `src_addr` is the model's `IPC_ADDR_INVALID` encoding, and it means
"let IP pick the primary address of the outgoing interface". **VERIFIED** `[ici]` (the field
comment states the value and the meaning).

`udp_command_inet` is the same fourteen fields in the same order, with `rem_addr`,
`interface received` and `src_addr` as structures, `inet_support` defaulting to 1 and
`incoming_intf_index` defaulting to -50; RIP never uses it. **VERIFIED** `[ici]`.

### 7.2 `ip_ext_route` — IP to RIP, redistribution

**VERIFIED** `[ici]`: a single field `redist info`, of type structure. It carries IP's
redistribution-information record, whose members RIP reads are `route_table_ptr`,
`rte_table_entry` and `redist_type`. **VERIFIED** `[v3.c]` (the `ExtRoute` executive).

### 7.3 `inet_encap_req` — UDP to IP

Not RIP's, but RIP's behaviour depends on three of its fields, which `rip_udp_v3` fills:
`dest_addr`, `src_addr`, `connection_class`, `Type of Service`, `src_mac_addr`, `vrf_index`, and
for a multicast RIP/RIPng/HSRP/OSPF-style port `multicast_major_port` and
`multicast_minor_port`. **VERIFIED** `[udp.c]`.

---

## 8. The RIP route table, metric handling and route preference

### 8.1 Lookup

`Rip_Rte_Table_Lookup(table, dest, mask, best_match)` **VERIFIED** `[sup.c]`:

- `best_match` true: longest-prefix-match lookup of `dest` alone, mask ignored;
- `best_match` false: exact (address, mask-length) lookup.

Every call site passes `best_match = (VERSION == RipC_RIPv1)`. **VERIFIED** `[v3.c]` (the
`response` and `ExtRoute` executives, and `rip_route_install`). So a **RIPv1 router does
longest-prefix matching inside its own RIP table** and a RIPv2 router does exact-prefix matching.
The practical effect: on a RIPv1 router an update for 10.1.2.0 can land on the existing entry for
10.0.0.0/8 and update *that* entry instead of creating a new one.

### 8.2 Metric arithmetic

**VERIFIED** `[v3.c]` (`response` enter).

```
metric = min(advertised_metric + cost(receiving interface), 16)
```

`cost` is the per-interface `Cost` attribute, default 1. There is **no** separate "hop" constant:
a cost of 3 on the receiving interface makes every route learned there 3 more expensive. Note the
asymmetry versus Cisco: the cost is applied on **receive**, by the receiver, not on send.

`16` is both the infinity value and the clamp. A route-map `set metric` is clamped to 16 as well.
**VERIFIED** `[sup.c]`.

Our port's two additions, both §18.12:

- the addition is done in 64 bits and saturated at both ends (§18.12n). The reference adds two
  plain `int`s and clamps afterwards, which is undefined behaviour for an advertised metric near
  `INT_MAX`; the decoded metric is additionally range-checked to 0..16 as it leaves the wire
  (§6.2), so nothing outside the protocol's range reaches the arithmetic at all;
- the metric of a route **learned from a neighbour** is floored at 1 (§18.12o). A route reached
  through a neighbour is at least one hop away, so it must not become a metric-0 entry, which is
  what `rip_rte_entry_is_directly_connected` (§8.4) tests for. The floor only bites on an
  interface whose `Cost` is 0 — the one in-range `Cost` (§14.3) that makes `advertised + cost`
  zero for the metric-0 a connected route is advertised with.

### 8.3 Equal-cost routes

RIP keeps **one** entry per prefix and installs **one** next hop. There is no equal-cost
multipath inside RIP. **VERIFIED** `[sup.c] [v3.c]` (the prefix tree holds one source object per
(address, mask length); no call site ever adds a second next hop).

The only thing the model does with an equal metric from a different gateway is the RFC 1058
optional heuristic (§11.4): if more than half of the route-invalid timer has already elapsed, the
next hop is **replaced** by the new gateway. Otherwise the update is ignored entirely — the timer
is not even refreshed, because the refresh only happens on the "same gateway" branch.

(IP's own FIB can still have several next hops for one prefix when *different* protocols install
them; that is `sim/docs/spec-ip-icmp.md` §13, not RIP.)

### 8.4 Preference between candidate RIP entries

`rip_new_rte_entry_is_better(existing, new)` — used only on the redistribution path (§12.2).
**VERIFIED** `[v3.c]` (the function's own ordered comment list and its branch sequence agree).

Order of preference, most preferred first:

1. a route to a directly connected network (metric 0 and a valid next hop);
2. a redistributed route (next hop `IPC_ADDR_INVALID` and metric below 16);
3. a finite-metric route learned from a neighbour;
4. a valid route with infinite metric;
5. an invalid route;
6. no route.

Tie-breaks: two redistributed routes — prefer the newer; two neighbour-learned routes — prefer
the lower metric; otherwise keep the existing route.

The implemented branch sequence is exactly:

```
new == nil                       -> keep existing
existing == nil                  -> take new
existing is directly connected   -> keep existing
new is directly connected        -> take new
new is redistributed             -> take new
existing is redistributed        -> keep existing
new->metric < existing->metric   -> take new
otherwise                        -> keep existing
```

### 8.5 What "redistributed" means

`rip_rte_entry_is_redistributed(e)` is `e->next_addr == IPC_ADDR_INVALID && e->metric < 16`.
**VERIFIED** `[v3.c]`. Consequences:

- a redistributed route is **never aged** (`rip_rte_timer_initialize` skips it);
- a redistributed route whose metric reaches 16 stops counting as redistributed, which is how the
  withdrawal path in §12.2 can set the metric to 16, start the flush timer and have the entry
  behave like an ordinary dying route;
- `rip_rte_new_entry_add` does **not** add a redistributed route to the IP common route table
  (the guard is the interrupt code being the redistribution code), because IP already owns that
  route under the originating protocol.

### 8.6 Adding an entry — `rip_rte_new_entry_add`

**VERIFIED** `[v3.c]`.

```
entry = zeroed RipT_Rte_Entry
if not FIRST_UPDATE: trigger a convergence-statistics event
entry.intf_rcvd      = table_index
entry.dest_net_addr  = copy(dest)
entry.next_addr      = copy(next_hop)
entry.metric         = metric
entry.permanent      = permanent
entry.dest_net_smask = copy(mask)
entry.timer          = op_ev_current()        # the current event, i.e. "not a real timer"
if iface != nil: entry.intf_name = iface->full_name
entry.route_tag = (update_version == RIPv1) ? 0 : 1

if routing_table_import_export_flag != IMPORT:
    entry.route_change_flag = true
    if metric != 0 and interrupt code != redistribution code and not permanent:
        rip_rte_timer_initialize(entry)        # starts the route-invalid timer
    if metric == 0:
        rip_rte_timer_kill(entry)

insert into the prefix tree by (dest, mask length)

if interrupt code != redistribution code:
    port_info = rip_ip_rte_port_info_create(table_index, name, next_hop, ip table)
    Rip_Support_Cmn_Rte_Table_Entry_Add(ip table, entry, dest, mask, next_hop,
        port_info, metric, rip proc id, table->admin,
        per-prefix distances, per-prefix count)
```

Three traps:

- the `route_tag` argument is **ignored** (it is marked unused); the tag is derived from
  `update_version`;
- `entry.timer` is initialised to the *current event handle*, so `op_ev_pending(entry.timer)` is
  false for a fresh metric-0 entry but the handle is not a null sentinel. Our port should use an
  explicit "no timer" value;
- the convergence statistic is suppressed while `FIRST_UPDATE` is true, which is what keeps the
  initial load of connected routes out of the convergence measurement.

`Rip_Support_Cmn_Rte_Table_Entry_Add` (**VERIFIED** `[sup.c]`) first applies the per-prefix
administrative-distance table, if configured, and only then calls IP's entry-add with the
resulting distance; if the per-prefix lookup fails the route is **not** installed in IP at all
(it stays in the RIP table).

### 8.7 Updating an entry — `rip_rte_entry_update`

Called when the metric and/or the next hop of an existing destination changes, so that IP sees
**one** update event rather than a withdraw followed by an add. **VERIFIED** `[v3.c]`.

```
intf_index = index of the receiving interface
new_mask = (update version is RIPv1) ? rip_smask_select(iface, advertised dest)
                                     : copy(advertised mask)

should_add = (entry->metric == 16) and the IP table has no entry for
             (advertised dest, current mask) at RIP's admin distance

if current mask == new_mask and not should_add:
    trigger a convergence event
    (VRF only: rebuild port info so a label is allocated)
    Ip_Cmn_Rte_Table_Entry_Update(ip table, dest, current mask, current next hop,
        rip proc id, new next hop, port info, new metric, entry)
    entry.intf_rcvd = intf_index
    entry.next_addr = copy(new next hop)
    entry.metric    = new metric
    entry.permanent = permanent
    entry.intf_name = iface->full_name
    if new metric != 0:
        entry.route_change_flag = true
        if not permanent: rip_rte_timer_initialize(entry)
    if new metric == 0: rip_rte_timer_kill(entry)
else:
    Ip_Cmn_Rte_Table_Route_Delete(ip table, dest, current mask, rip proc id)
    delete the RIP entry for (dest, current mask)
    rip_rte_new_entry_add(... dest, new_mask, new next hop, new metric,
                          tag, permanent, update version, intf_index)
```

The `should_add` term is the fix for a route that a link or node failure already removed from IP's
table while leaving it (poisoned) in RIP's table: without it the update would try to update a
non-existent IP entry.

### 8.8 Mask selection for a RIPv1 update — `rip_smask_select`

**VERIFIED** `[v3.c]`.

```
if no interface:                        return the classful default mask of dest
if classful(dest) == classful(interface primary address):
                                        return the interface's primary mask
for each secondary address range:
    if classful(dest) == classful(secondary address):
                                        return that secondary mask
return the classful default mask of dest
```

`rip_net_address(a)` is `a` masked with its own classful default mask. **VERIFIED** `[v3.c]`.

This is the classic RIPv1 rule: a subnet of the receiving interface's own major network inherits
the interface's mask; anything else gets its natural class mask. There is no VLSM and no
host-route case.

### 8.9 The route-install callback IP calls back into

`rip_route_install(fast_index, params_array, cmn_rte_table, dest, mask)` is registered in RIP's
process record so IP can ask RIP to re-install its route when the current owner of a prefix
withdraws. **VERIFIED** `[v3.c]`.

```
table, index = the RIP table matching cmn_rte_table
entry = Rip_Rte_Table_Lookup(table, dest, mask, params[index]->version == RIPv1)
port_info = rip_ip_rte_port_info_create(entry->intf_rcvd, entry->intf_name,
                                        entry->next_addr, cmn_rte_table)
Rip_Support_Cmn_Rte_Table_Entry_Add(cmn_rte_table, entry, entry->dest_net_addr,
    classful_default_mask(entry->dest_net_addr), entry->next_addr, port_info,
    entry->metric, table->routeproc_id, table->admin, per-prefix...)
return SUCCESS
```

Note the defect to reproduce or to fix deliberately: the mask handed to IP is the **classful
default mask of the destination**, not `mask` and not `entry->dest_net_smask`. On a RIPv2 router
with subnetted networks, a route re-installed through this callback is installed with the wrong
prefix length. The function also dereferences `entry` without a null check, so a callback for a
prefix RIP no longer has crashes the real model. **VERIFIED** `[v3.c]`. Our port must null-check
and should use `entry->dest_net_smask`; §18.12 records the deviation.

The function is also explicitly documented in the source as "may be invoked by other processes",
and it touches no state variable — only the parameter array it was given. Our port must keep that
property, because it is called from inside IP's event, not RIP's.

---

## 9. Timers

RIP has exactly four kinds of timer. All are self interrupts on the RIP process; three of them
share the interrupt code 10002 and are told apart by the event state and the entry's
`garbage_collection_started` flag.

| timer | code | interval | per | cancels |
|---|---|---|---|---|
| regular update | 10000 | `UPDATE_INTERVAL` (default 30 s), **no jitter** | routing instance | a pending triggered update, when it fires |
| triggered update | 10001 | uniform(1, 5) s | routing instance | — |
| route invalid | 10002 | `TIMEOUT_VAL` (default 180 s) | route entry | replaced by the flush timer |
| flush (garbage collection) | 10002 | `GAR_COLL_VAL` = `Flush` − `Route Invalid` (default 240 − 180 = **60 s**) | route entry | — |

**VERIFIED** `[v3.c]` for the mechanics, `[attr]` for the defaults.

The default garbage-collection interval is **60 s**, not the 120 s of RFC 1058, because OPNET
exposes the absolute `Flush` time (240 s) rather than the interval and subtracts. The attribute
defaults are 240.0 and 180.0, while the `120` the attributes also offer as a named symbol for
`Flush` would give a *negative* interval and be clamped to 0 (§4.7). **VERIFIED** `[attr]`
(`Flush` default decoded as the IEEE-754 double 240.0 with named symbols `NOT_USED` → 1e100,
`120` → 120.0 and `240` → 240.0; `Route Invalid` default 180.0 with `NOT_USED` → 1e100 and
`180` → 180.0).

Those two rows only matter when simulation efficiency is **disabled**. In the model's default
configuration (§14.4) both route timers are 1e100 and no route-timer event is ever scheduled.

### 9.1 `rip_regular_update_schedule`

**VERIFIED** `[v3.c]`.

```
next = now + UPDATE_INTERVAL
if SILENT_PROCESS is disabled and
   (simulation efficiency is disabled or next < update_stop_time):
       REGULAR_UPDATE_TIMER = schedule self(next, 10000) with event state {instance, nil}
```

So: a silent process never schedules a regular update at all, and under simulation efficiency the
chain of regular updates simply stops once the next one would fall past the stop time.

There is **no randomisation of the regular interval**. Routers are de-synchronised only by their
random `Start Time` (§14.1). **VERIFIED** `[v3.c]` (the only distribution loaded is the
triggered-update one).

### 9.2 `rip_triggered_update_schedule`

**VERIFIED** `[v3.c]`. Returns SUCCESS only when it actually scheduled an event.

```
if SILENT_PROCESS is disabled and FIRST_UPDATE is false:
    if no triggered update is pending:
        t = now + outcome(uniform(1,5))
        if simulation efficiency is disabled or t < update_stop_time:
            TRIGGERED_UPDATE_TIMER = schedule self(t, 10001) with state {instance, nil}
            return SUCCESS
return FAILURE
```

This is the whole of the model's "holddown" for triggered updates: a 1-to-5-second random delay,
and **at most one pending triggered update per routing instance**, so any number of changes inside
that window coalesce into one message. The `Holddown` attribute (§14.1) is unrelated and has no
effect on the simulation.

`FIRST_UPDATE` suppresses triggered updates until the first regular update has gone out, so
nothing is advertised before the configured start time.

### 9.3 Route timers

`rip_rte_timeout_schedule(entry, t)` schedules a self interrupt at `now + t` with code 10002 and
event state `{instance, entry}`, **unless** `t` is `RIPC_TIMER_INFINITY` (1e100), in which case it
schedules nothing — which is how simulation-efficiency mode disables ageing. **VERIFIED**
`[v3.c]`.

`rip_rte_timer_initialize(entry)` — refresh:

```
if entry->timer is pending:
    cancel it
    entry->garbage_collection_started = false
if entry is not a redistributed route:
    rip_rte_timeout_schedule(entry, TIMEOUT_VAL)
```

Note the order: the garbage-collection flag is cleared **only** when a timer was actually pending.
An entry whose flush timer has already been cancelled elsewhere keeps the flag. **VERIFIED**
`[v3.c]`.

`rip_rte_timer_kill(entry)` cancels the pending timer and leaves the flag alone.

`rip_rte_deletion_process_start(table, entry)` — start garbage collection:

```
if entry->timer is pending: cancel it
rip_rte_timeout_schedule(entry, GAR_COLL_VAL)
entry->garbage_collection_started = true
entry->metric = 16
port_info = rip_ip_rte_port_info_create(entry->intf_rcvd, nil, IPC_ADDR_INVALID, ip table)
Ip_Cmn_Rte_Table_Entry_Update(ip table, entry->dest_net_addr, entry->dest_net_smask,
    entry->next_addr, rip proc id, IPC_ADDR_INVALID, port_info, 16, entry)
trigger a convergence event
entry->route_change_flag = true
```

The entry stays in both tables, with metric 16 and an invalid next hop in IP's table, until the
flush timer fires. **VERIFIED** `[v3.c]`.

Note what the pseudocode does **not** do: it never assigns `entry->next_addr`. The invalid address
is the *new next hop argument* handed to `Ip_Cmn_Rte_Table_Entry_Update`, while `entry->next_addr`
is still passed as the old one and keeps the gateway the route was learned from — exactly as
`rip_link_fail` (§13.3) leaves it alone. That matters twice: a RIPv2 poison-reverse advertisement
of the entry still carries the real gateway in its Next Hop slot (§10.3), and
`next_gateway_same` in the entry loop (§11.4) still recognises an update from that gateway.
**VERIFIED** `[v3.c]` (no assignment to `next_addr` anywhere in the function).

Our port must also not touch IP's table at all when the entry being poisoned is a
**redistributed** one: RIP never installed it (§8.5), so installing a metric-16 entry with an
invalid next hop for it creates a RIP-owned black hole for a prefix RIP does not own (§18.14.2).

### 9.4 Simulation-efficiency mode

Two simulation attributes, read once per simulation: `RIP Sim Efficiency` (0 disabled, anything
else enabled, **default Enabled**) and `RIP Stop Time` (double seconds, **default 65.0**) — see
§14.4, and note that this is the model's *default* configuration, not an opt-in. When enabled:

- `TIMEOUT_VAL` and `GAR_COLL_VAL` become 1e100, so **no route ever ages out**;
- regular and triggered updates are only scheduled while their firing time is before the stop
  time, so all RIP traffic ceases after it;
- if `UPDATE_INTERVAL >= update_stop_time`, the stop time is raised to `2 * UPDATE_INTERVAL + 5`
  and a log entry is written, so that at least a couple of updates happen;
- a redistribution event that arrives after the stop time writes the "redistributed route will
  not be propagated" log.

**VERIFIED** `[v3.c]`.

---

## 10. Output processing

### 10.1 `rip_rte_message_broadcast(table, update_code)`

**VERIFIED** `[v3.c]`.

```
for i in 0 .. number of IP interfaces - 1:
    rip_intf = RIP interface record i
    ip_intf  = IP interface record i
    if rip_intf.operational_mode != Active: continue        # silent or disabled
    if the table is a VRF table and interface i is not in that VRF: continue
    if update_code == TRIGGERED or rip_intf.triggered_mode == false
                                or FIRST_UPDATE == true:
        primary = ip_intf's primary address range
        if rip_intf.send_version != None:
            rip_rte_message_send(update_code, primary, i, table)
        for each secondary address range s of ip_intf:
            if rip_intf.advertise_mode is Split Horizon or SH+PR,
               and classful(primary.address) == classful(s.address):
                   continue                 # do not source a second update
            if rip_intf.send_version != None:
                rip_rte_message_send(update_code, s, i, table)

for every entry in the table: entry.route_change_flag = false
FIRST_UPDATE = false
```

Four consequences:

- one message **per address range**, not per interface: an interface with a primary and two
  secondary addresses in different major networks sends three messages per update;
- a `Triggered Extension` interface is silent on **regular** updates after the first one — the
  first update is always sent so that neighbours learn the table once;
- the change flags are cleared after the broadcast over *all* interfaces, so one triggered update
  serves every interface;
- `FIRST_UPDATE` is cleared by the first broadcast of either kind.

### 10.2 `rip_rte_message_send(update_code, addr_range, intf_index, table)`

**VERIFIED** `[v3.c]`.

Destination and version selection first:

```
dest = (send_version == RIPv2) ? 224.0.0.9
                               : node_broadcast(addr_range.address, addr_range.mask)
update_version = (send_version == RIPv1&2) ? RIPv2 : send_version
send_compatibility = (send_version == RIPv1&2) and (COMPATIBILITY == RipC_Both)
```

So the four send modes are:

| `Send Version` | `Send Style` | destination | entry version | second packet |
|---|---|---|---|---|
| `Version1` | any | subnet broadcast | 1 | no |
| `Version2` | any | 224.0.0.9 | 2 | no |
| `Version1&2` | `Broadcast` | subnet broadcast | 2 | no |
| `Version1&2` | `Broadcast & Multicast` | subnet broadcast | 2 | yes — a RIPv1 broadcast copy (§10.5) |
| `None` | any | — | — | no message at all |

Note that `Version1&2` with `Broadcast` sends **RIPv2-format entries to the broadcast address**,
which is RFC 2453's "RIP-1 compatibility: broadcast" switch, and that even with
`Broadcast & Multicast` the first packet goes to the **broadcast** address, not to 224.0.0.9,
because the destination test is `send_version == RIPv2` and `Version1&2` is a different value.
**VERIFIED** `[v3.c]`.

Then the entry loop, for every entry of the table in prefix-tree order:

```
if update_code == TRIGGERED and entry.route_change_flag == false: continue
switch advertise_mode:
  case RipC_Actual:                           emit(entry, metric = entry.metric)
  case RipC_Split_Horizon:
      suppress = (entry.dest_net_addr != entry.next_addr)
                 and (entry.intf_rcvd == intf_index)
      if not suppress:                        emit(entry, metric = entry.metric)
  case RipC_Split_Horizon_With_Poison_Reverse:
      poison = (entry.dest_net_addr != entry.next_addr)
               and (entry.intf_rcvd == intf_index)
      emit(entry, metric = poison ? 16 : entry.metric)
  default: end the simulation with an "unknown advertisement mode" error
```

`emit` fills one slot of the pending update set (§10.3), applies the outgoing route filter, and
advances the slot index only when the filter passes — a filtered route is simply overwritten by
the next one.

Packet assembly:

```
if slot index reaches 25:
    (if send_compatibility: snapshot the 25 entries for the RIPv1 copy)
    attach the update set to the packet; op_pk_bulk_size_set(pk, 25 * 160)
    rip_send(pk, 520, 520, addr_range.address, dest, intf_index)
    (if send_compatibility: rip_compatibility_send(...))
    create a new packet only if entries remain; slot index = 0
after the loop, if slot index != 0:
    copy the used slots into a right-sized update set
    (if send_compatibility: snapshot it)
    attach it; op_pk_bulk_size_set(pk, slot index * 160)
    rip_send(...); (compatibility copy)
else if a packet exists:
    destroy it (a message with no entries is never sent)
```

**VERIFIED** `[v3.c]`. So: a table of 60 advertisable entries produces 3 messages per address
range (25, 25, 10), and a triggered update with no changed entries produces **no** message.

### 10.3 What goes in each entry slot

**VERIFIED** `[v3.c]` — identical in all three advertisement modes.

| slot member | value |
|---|---|
| `metric` | the entry's metric, or 16 under poison reverse |
| `update_version` | the resolved update version (1 or 2) |
| `route_tag` | the entry's `route_tag` (0 or 1) |
| `next_hop` | the entry's next hop **only when** the update version is RIPv2 **and** that next hop falls inside the outgoing address range; otherwise `IPC_ADDR_INVALID` |
| `dest_net_smask` | 0.0.0.0 for a RIPv1 update; the entry's mask for RIPv2; the classful default mask when auto-summary rewrote the address |
| `dest_net_addr` | see auto-summary below |

Auto-summary rule:

```
if send_version == RIPv2 and AUTO_SUMMARY == false:
    dest_net_addr = entry.dest_net_addr                       # advertise as stored
else:
    if classful(addr_range.address) != classful(entry.dest_net_addr):
        dest_net_addr = classful(entry.dest_net_addr)          # summarise
        if update_version == RIPv2:
            dest_net_smask = classful_default_mask(entry.dest_net_addr)
    else:
        dest_net_addr = entry.dest_net_addr
```

In words: a subnet is advertised with its real prefix only when the outgoing interface is in the
**same major network**; crossing a major-network boundary collapses it to the classful network.
Turning `Auto Summary` off is only honoured when the interface is sending pure RIPv2 — with
`Version1&2` the summary still happens. **VERIFIED** `[v3.c]`.

### 10.4 `rip_send`

**VERIFIED** `[v3.c]`.

```
write RIP.Traffic Sent (bits/sec)     = op_pk_total_size_get(pk), then 0
write RIP.Traffic Sent (packets/sec)  = 1, then 0
write the global RIP.Traffic Sent (bits/sec) = size, then 0
fill the reused udp_command_v3 ICI:
    local_port = 520, rem_port = 520, rem_addr = dest, src_addr = source address,
    strm_index = outgoing interface index,
    "routing instance" = the VRF index of that interface,
    connection_class = 1
op_ici_install(ici); op_pk_send_forced(pk, output_strm)
status = the ICI's "status"            # written by UDP during the nested call
```

`op_pk_send_forced` means UDP (and through it IP) runs **nested inside** RIP's event, so the
packet has left the node before `rip_send` returns. Our port must keep that: the forced send is
observable in event ordering.

### 10.5 `rip_compatibility_send`

**VERIFIED** `[v3.c]`. Takes the snapshot of the update set that was just sent as RIPv2, rewrites
every slot to `update_version` = 1, mask = `IPC_ADDR_INVALID`, `route_tag` = 0, re-applies the
auto-summary rewrite of the destination, attaches it to a fresh `rip_message2`, charges
`update_size * 160` bits, and sends it to the **subnet broadcast** address on the same interface
with the same ports. The mask really is `IPC_ADDR_INVALID` here and **not** the `IpI_Default_Addr`
(0.0.0.0) the three main RIPv1 paths write; a RIPv1 receiver never reads the field, so the
difference is wire content only. Our port reproduces both. **VERIFIED** `[v3.c]`
(`rip_compatibility_send` versus the three `rip_rte_message_send` sites).

So `Send Version` = `Version1&2` with `Send Style` = `Broadcast & Multicast` produces **two**
packets per address range per update, both to the broadcast address: one carrying version-2
entries and one carrying version-1 entries. The name of the attribute suggests the first is
multicast; the code sends it to the broadcast address. **VERIFIED** `[v3.c]` (the destination is
computed before the compatibility branch and depends only on `send_version == RipC_RIPv2`).

### 10.6 Route filters on output

If the interface has a filter record, the destination address of the slot (after the auto-summary
rewrite) and the entry's stored mask are passed to IP's ACL route-apply for the *outbound*
pre-filter; a route that fails is not advertised. **VERIFIED** `[v3.c]`. Interface filters fall
back to the router-wide `Route Filters` when the interface row leaves them unset (§4.8).

---

## 11. Input processing

### 11.1 `rip_receive`

**VERIFIED** `[v3.c]`. Runs in the `wait` (or `idle`) exit executive.

```
pk  = op_pk_get(input_strm)
ici = op_intrpt_ici()
if ici == nil:  src_port = -1 ; src_addr = 0.0.0.0
else:
    src_port = ici's "rem_port"
    if src_port != 521: src_addr = ici's "rem_addr"
write RIP.Traffic Received (bits/sec)    = op_pk_total_size_get(pk), then 0
write RIP.Traffic Received (packets/sec) = 1, then 0
write the global RIP.Traffic Received (bits/sec) = size, then 0
return pk
```

Every RIP packet that reaches the module is counted, including Requests, packets that will be
rejected by the version filter, and packets a non-gateway will throw away. **VERIFIED** `[v3.c]`.

### 11.2 `response` — the acceptance gate

**VERIFIED** `[v3.c]`.

```
if gateway_status == false:
    destroy pk; ignore
else:
    locate the receiving interface from src_addr (IP's local-network lookup)
    if no interface found
       or src_addr is one of our own addresses
       or src_port != 520:
           destroy pk; ignore
    else:
        intf_index = IP interface index for the port info
        current_routing_instance = VRF of that interface, else the global instance
        if no RIP process for that instance:
            destroy pk; ignore          # RIP configured across the link but not here
        else:
            rip_intf = RIP interface record intf_index
            ip_rte_table = the instance's IP table
```

The self-address test is what keeps a node from processing its own broadcast.

The `gateway_status == false` arm is unreachable in this model: a node with `gateway_status` false
never leaves `init_rte_table` for `wait` (see §4.6), so `response` is never entered on it. Our
port should keep the test anyway — it costs nothing and it is the only thing standing between a
mis-wired node and a null route table — but no test can exercise it.

### 11.3 Version filtering

**VERIFIED** `[v3.c]`.

```
total_bytes       = op_pk_total_size_get(pk) / 8
num_route_updates = (total_bytes - 4) / 20
update_set        = pk's "routing information"
update_ver        = update_set.update_array[0].update_version     # entry 0 only

ignore the whole packet if
    (rec_version == RIPv2 and update_ver == RIPv1) or
    (rec_version == RIPv1 and update_ver == RIPv2) or
    (rec_version == None)
```

Note: only entry 0's version is examined — the model assumes all entries of a message share a
version, and the comment in the source says so. `rec_version` values `RIPv1_2` (3) and the
unresolved `RIP_default` (4) accept both. **VERIFIED** `[v3.c]`.

An ignored packet is still destroyed, and the update set is still freed, because the destroy and
free happen after the entry loop regardless. **VERIFIED** `[v3.c]`.

### 11.4 The entry loop

**VERIFIED** `[v3.c]`. Pseudocode in our own words, in exactly the model's order:

```
trigger_update_signal = false
for i in 0 .. num_route_updates - 1:
    u = update_set.update_array[i]

    dest_mask = (update_ver == RIPv1) ? rip_smask_select(receiving iface, u.dest_net_addr)
                                      : u.dest_net_smask

    if the interface has a filter and the inbound pre-filter rejects
            (u.dest_net_addr, dest_mask):
        continue

    metric = min(u.metric + cost(rip_intf), 16)

    next_hop = (u.next_hop == IPC_ADDR_INVALID) ? src_addr : u.next_hop

    entry = Rip_Rte_Table_Lookup(table, u.dest_net_addr, dest_mask,
                                 VERSION == RIPv1)

    # ---- case A: no such route ------------------------------------------
    if entry == nil:
        if metric != 16:
            rip_rte_new_entry_add(table, iface, u.dest_net_addr, dest_mask,
                next_hop, metric, u.route_tag,
                rip_intf.triggered_mode,        # -> permanent
                u.update_version, intf_index)
            trigger_update_signal = true
        continue

    # ---- case B: the existing route is a redistributed one ---------------
    if entry is redistributed:
        if entry.metric < u.metric: continue        # note: u.metric, not metric
        mask2 = (update_ver == RIPv1) ? rip_smask_select(iface_ptr, entry.dest_net_addr)
                                      : entry.dest_net_smask
        if the IP table has an entry for (entry.dest_net_addr, mask2):
            if that entry's admin distance >= RIP's admin distance:
                rip_rte_new_entry_add(table, iface, u.dest_net_addr, mask2,
                    next_hop, metric, u.route_tag,
                    rip_intf.triggered_mode, u.update_version, intf_index)
                trigger_update_signal = true
        continue

    # ---- case C: ordinary route ------------------------------------------
    next_gateway_same = (entry.next_addr == src_addr)
    if next_gateway_same and entry.metric != 16
                         and not entry.garbage_collection_started:
        rip_rte_timer_initialize(entry)             # refresh the invalid timer

    if (next_gateway_same and entry.metric != metric) or (metric < entry.metric):
        rip_rte_entry_update(table, entry, entry.next_addr, entry.dest_net_smask,
            next_hop, metric, port_info, iface, u, rip_intf.triggered_mode)
        if metric == 16:
            rip_rte_deletion_process_start(table, entry)
        trigger_update_signal = true

    else if (not next_gateway_same) and entry.metric == metric
            and entry.metric != 16 and not entry.garbage_collection_started:
        # RFC 1058 optional heuristic
        if entry.timer is pending and
           (op_ev_time(entry.timer) - now) < TIMEOUT_VAL / 2:
                rip_rte_entry_update(table, entry, entry.next_addr,
                    entry.dest_net_smask, next_hop, metric, port_info, iface, u,
                    rip_intf.triggered_mode)
        # note: no trigger_update_signal here

destroy pk
free the update set
if trigger_update_signal: rip_triggered_update_schedule()
```

Behavioural points that an implementation gets wrong if it follows the RFC instead of the model:

1. **The timer is refreshed before the metric comparison**, and only when the update came from the
   current next hop. An update from a *different* gateway with an equal metric never refreshes the
   timer, so a route whose own gateway goes quiet still times out even though the network is
   reachable through a second neighbour, until the half-timeout heuristic kicks in.
2. **A route is adopted when the metric merely differs**, not only when it improves — but only
   from the same gateway (`next_gateway_same and entry.metric != metric`). A *worse* metric from
   the current next hop is accepted immediately, which is the correct RIP behaviour.
3. **Metric 16 from the current gateway** both updates the entry (through
   `rip_rte_entry_update`) and starts the deletion process, so the entry ends with metric 16, the
   flush timer running and the change flag set.
4. **Metric 16 for an unknown destination is discarded** (case A requires `metric != 16`), so a
   poisoned route for a prefix this router does not know creates nothing.
5. **The heuristic does not trigger an update.** Changing the next hop with an unchanged metric
   produces no triggered update, and the route-change flag is still set inside
   `rip_rte_entry_update`, so the change goes out with the next *regular* update.
6. The heuristic condition is "remaining time to the invalid timer is less than half of
   `TIMEOUT_VAL`", i.e. more than half the invalid timer has already elapsed.
7. In case B the comparison uses the **raw advertised** metric `u.metric`, not the
   interface-adjusted `metric`, which makes a redistributed route slightly harder to displace than
   the arithmetic elsewhere would suggest. **VERIFIED** `[v3.c]`; this looks like an oversight but
   it is what the model does.
8. In case B the RIPv1 mask is computed from a **different** interface pointer (`iface_ptr`) from
   the one the rest of the loop uses (`ip_iface_elem_ptr`). `iface_ptr` is declared in the FSM's
   temporary-variable block with the initialiser `OPC_NIL` and is never assigned anywhere in
   `rip_v3`, so the call is *not* an uninitialised read: it is always `rip_smask_select(nil, …)`,
   which takes that function's first branch and returns the **classful default mask of the stored
   destination**. The observable effect is that on a RIPv1 router a redistributed route can only
   ever be displaced at its classful prefix length, never at the receiving interface's prefix
   length — which also makes the `ip_cmn_rte_table_entry_exists` probe that follows look for the
   wrong prefix whenever the route is subnetted. **VERIFIED** `[v3.c]` (declaration with
   initialiser in the temp-variable block; no assignment anywhere in the file; the nil branch of
   `rip_smask_select`). Our port must use the receiving interface; §18.12 records it.

9. The per-entry mask object `dest_smask` is destroyed at exactly **one** place in the loop — the
   heuristic branch — and nowhere else. For a RIPv1 update that object was freshly created by
   `rip_smask_select` and leaks on every other path; for a RIPv2 update it is *not* a fresh object
   at all but the packet's own `dest_net_smask`, so the heuristic branch destroys an address that
   still belongs to the received update set. Our port must own the mask explicitly: copy it for
   RIPv2 and free it on every path. **VERIFIED** `[v3.c]` (one `ip_address_destroy (dest_smask)`
   call in the state, inside the heuristic branch).

### 11.5 Requests

RIP **never generates a Request**: no code path writes `command` = 1. `rip_rte_message_create`
always writes 2. A received Request is counted by `rip_receive` and then dropped by the empty
`request` state. **VERIFIED** `[v3.c]`.

---

## 12. Redistribution

### 12.1 Redistribution into RIP — configuration

`rip_redist_init(params, ip_table, rip_table)` **VERIFIED** `[v3.c]`:

```
redist = child 0 of params' "Redistribution"
default_metric = redist's "Default Metric"
protos = child 0 of redist's "Routing Protocols"
for every dynamic-protocol id p:
    rip_redist_set(ip_table, rip_table, p, protos, default_metric)
register the route-map callbacks for RIP:
    match  -> rip_support_rte_entry_match
    alter  -> rip_support_rte_entry_alter
register the route-entry print procedure for RIP
```

`rip_redist_set` **VERIFIED** `[v3.c]`:

- maps the protocol id to the attribute name used under `Routing Protocols`:
  `Directly Connected`, `Static`, `BGP`, `OSPF`, `EIGRP`, `IGRP`, `IS-IS`;
- **RIP itself is skipped outright**, with the stated reason that RIP supports only one process
  per node, so it can never redistribute another RIP process;
- a custom routing protocol is accepted with the default metric and no further configuration;
- for each row of the named protocol's compound attribute (more than one row is only honoured for
  EIGRP and OSPF; for every other protocol the row count is forced to 1):
  - read `Redistribution`; skip the row when disabled;
  - read the process selector: OSPF uses the string `Process Tag`, EIGRP uses the integer
    `AS Number`, everything else has no selector;
  - skip the row if the resulting routing-process id equals RIP's own;
  - read `Metric`; if it is "not configured" (-1), fall back to `Default Metric`; if that is also
    not configured, ask IP's support package for a vendor- and OS-specific default and interpret
    it — the interpretation may itself say "redistribution disabled", in which case the row is
    skipped;
  - for BGP read `Redistribution Type` (and force "IBGP and EBGP" for a VRF table);
  - read `Route Map / Route Policy`; `None` means no map;
  - if the metric is still invalid and there is no route map with a metric-setting statement, skip
    the row;
  - install a redistribution-matrix entry in IP: (to = RIP's process id, from = that protocol's
    process id, metric, BGP type, IPv4 family, route map).

Two details that only bite the multi-row protocols (EIGRP and OSPF, the only two for which the row
count is not forced to 1): the route-map handle is declared once *outside* the row loop and never
cleared, so a row whose `Route Map / Route Policy` is `None` silently inherits the previous row's
map; and the `Default Metric` parameter is a by-value copy that the vendor-default lookup
overwrites, so the looked-up value also applies to the protocol's later rows. **VERIFIED**
`[v3.c]`. Our port should scope both per row.

The custom-protocol row goes through the older, non-Inet matrix-install entry point, so it carries
no address family and no route map; every other row goes through the Inet one with IPv4 and the
row's map. **VERIFIED** `[v3.c]`.

`rip_support_rte_entry_alter` supports exactly one set attribute, the metric, and exactly one set
operation on it, "assign", clamping the result to `RIPC_MAX_METRIC` = 16. A **different operation**
on the metric fails silently; only an **unknown set attribute** writes a log entry, and that entry
goes to one of IP's route-map log handles (`ip_nl_rte_map_invalid_set_log_write`, with the class
string `RIP`), not to any of RIP's own handles in §16.1. A nil entry pointer or a nil value pointer
fails before the switch. **VERIFIED** `[sup.c]`.

`rip_support_rte_entry_match` supports the match properties: none (always matches), IP address
(prefix match on destination and mask), next hop (prefix match on the next hop with an invalid
mask), metric (integer equality), route type (RIP routes are always reported as *internal*), and
redistribution protocol (the match list is scanned and must contain RIP's dynamic-protocol id).
Anything else writes an entry through IP's route-map match log
(`ip_nl_rte_map_invalid_match_log_write`, class string `RIP`) and returns false.
**VERIFIED** `[sup.c]`.

### 12.2 Redistribution into RIP — the `ExtRoute` executive

**VERIFIED** `[v3.c]`. Entered by a process interrupt with code -100 carrying an `ip_ext_route`
ICI.

```
ici         = op_intrpt_ici()
redist_info = ici's "redist info"
ip_table    = redist_info.route_table_ptr
current_routing_instance = VRF index of ip_table, else the global instance
ip_route    = redist_info.rte_table_entry
redist_type = redist_info.redist_type
dest        = ip_route's destination ; mask = ip_route's mask
ignore_route = false

entry = Rip_Rte_Table_Lookup(RIP table, dest, mask, VERSION == RIPv1)

if entry == nil:
    best = rip_redist_get_best_route(...)      # nil for a withdrawal or if all filtered
    if best != nil:
        rip_rte_new_entry_add(RIP table, nil, best.dest, best.mask, best.next_addr,
            best.metric, RIPC_VAL_TAG, permanent=false, VERSION, table_index=-1)
    else:
        ignore_route = true
else:
    best = rip_redist_get_best_route(...)
    if best == nil and entry is redistributed:
        # withdraw
        trigger a convergence event
        entry.metric = 16
        entry.route_change_flag = true
        entry.garbage_collection_started = true     # NOTE: no timer is scheduled
    else if best != nil:
        if entry.timer is pending: cancel it
        delete the IP entry for (entry.dest, entry.mask, rip proc id)
        delete the RIP entry for (entry.dest, entry.mask)
        rip_rte_new_entry_add(RIP table, nil, best.dest, best.mask, best.next_addr,
            best.metric, RIPC_VAL_TAG, permanent=false, VERSION, table_index=-1)
    else:
        ignore_route = true          # a withdrawal of a route RIP owns internally

if not ignore_route: rip_triggered_update_schedule()
if simulation efficiency is enabled and now > update_stop_time:
    write the "redistributed route will not be propagated" log
destroy best (if any); destroy the redistribution info; destroy the ICI
```

The withdrawal path is worth singling out: it sets `garbage_collection_started` to true but
**schedules no flush timer** (the source comment says the timer is needed, but
`rip_rte_timeout_schedule` is never called). The poisoned entry therefore stays in the RIP table
forever, advertised with metric 16 in every update, and IP's entry is not updated either.
**VERIFIED** `[v3.c]` (the branch contains no scheduling call and no IP-table call). Our port
should schedule the flush timer and update IP; §18.12 records it.

Also note `table_index = -1` for every redistributed entry, so `entry.intf_rcvd` is -1: split
horizon can never suppress a redistributed route (no interface index equals -1), and poison
reverse never poisons one.

`rip_redist_get_best_route` **VERIFIED** `[v3.c]` (read to the end of the directly-connected
branch; the remaining branches follow the same shape):

- a withdrawal type returns nil after recording the source protocol;
- a "direct" update builds a candidate with next hop `IPC_ADDR_INVALID` and metric taken from the
  redistribution matrix for (RIP, source protocol); the sentinels "use IGP metric" and "use the
  redistributed protocol's metric" are replaced by the IP next hop's own metric;
- the route map, if any, is applied and may rewrite the metric; an invalid metric after that
  rejects the candidate;
- the candidate is accepted only if `rip_new_rte_entry_is_better(existing, candidate)` (§8.4);
- otherwise the IP entry's backup list is walked in administrative-distance order and the first
  candidate that passes its route map is returned.

### 12.3 Redistribution out of RIP

RIP does not push its routes to other protocols itself. It installs them in IP's common route
table with its own process id and administrative distance (§8.6), registers itself as a routing
process in that table, and sets the RIP bit in the table's "protocols initialised" mask so that
IP does not start the initial redistribution before every protocol of the node is up. IP's
redistribution machinery then delivers RIP's routes to whichever protocol asked for them, running
RIP's own match and alter callbacks for route maps. **VERIFIED** `[v3.c] [sup.c]`.

For our port that means: install through `RouteApi::install` with `proto = rip`, and register a
`set_redistribution_sink` only if RIP needs to *see* other protocols' changes (it does not — IP
pushes them as the -100 interrupt instead; §19.2).

---

## 13. Failure and recovery

Failure and recovery interrupts are disabled in `init` and enabled when `init_rte_table` runs, so
they only matter once RIP is up. In `import_rte_table` they are disabled again. **VERIFIED**
`[v3.c]`.

The `wait` exit executive classifies the interrupt source (§4.11) into "this node" or "a duplex
link attached to an interface that runs RIP"; anything else sets neither flag and the FSM takes
the default arc back to `wait`.

### 13.1 Node failure — `rip_node_fail`

**VERIFIED** `[v3.c]`. Runs for **every** routing instance.

```
for every routing instance:
    if CLEAR_ROUTES (Failure Impact == "Clear Route Table"):
        for every entry:
            mask = entry.dest_net_smask, or rip_smask_select(iface(entry.intf_rcvd), dest)
                   when the stored mask is invalid
            delete the IP entry for (dest, mask, rip proc id)
            cancel the entry's timer if pending
        clear the whole RIP table (frees every entry)
    else:                      # "Retain Route Table"
        for every entry:
            entry.garbage_collection_started = false
            cancel the entry's timer if pending
    cancel the pending triggered update
    cancel the pending regular update
```

So a failed node keeps no timers in either mode; the difference is only whether the tables are
emptied. In the retain mode the garbage-collection flags are cleared, so a route that was dying
when the node failed comes back as a live route.

### 13.2 Node recovery — `rip_node_recover`

**VERIFIED** `[v3.c]`.

```
for every routing instance:
    if CLEAR_ROUTES:
        for i in 0 .. ip_iface_table_size - 1:
            if RIP interface i is Disabled: continue
            if interface i is a loopback or has no connected link:
                link is up; clear interface i's triggered mode
            else:
                link is up iff the connected link's "condition" attribute is enabled
            if the link is not up: continue
            add a metric-0 route for interface i's primary address range
    else:
        set route_change_flag on every entry
    if rip_triggered_update_schedule() failed:
        write the "route table cleared, no updates" log
    rip_regular_update_schedule()
```

Two asymmetries versus initialisation: only the **primary** address range is restored (secondary
addresses are not), and the `update_version` argument is the interface's **receive** version
rather than the router version, which only affects the derived `route_tag`. **VERIFIED** `[v3.c]`.

A recovered node schedules its next regular update at `now + UPDATE_INTERVAL`, so the first
post-recovery regular update is one full interval away; the triggered update (1–5 s) is what gets
the tables out quickly.

### 13.3 Link failure — `rip_link_fail(intf_index, ...)`

**VERIFIED** `[v3.c]`. The failed interface index came from the `wait` exit executive. The
function walks the failed physical interface and all of its subinterfaces (it starts at
`intf_index` and stops at the next physical interface), and for each one scans the whole route
table:

```
for counter from intf_index while counter is a subinterface of it:
    for every entry in the table:
        if entry.intf_rcvd != counter: continue
        mask = entry.dest_net_smask, or rip_smask_select(iface, dest) if invalid
        delete the IP entry for (dest, mask, rip proc id)
        cancel the entry's timer if pending
        if entry.metric != 0:
            rip_rte_timeout_schedule(entry, GAR_COLL_VAL)      # start the flush timer
        entry.metric = 16
        entry.permanent = false            # so a triggered-ext route can now die
        entry.route_change_flag = true
        entry.garbage_collection_started = true
return true
```

Always returns true, so `link_fail_rec` always schedules a triggered update. Note that a
**metric-0 (connected) route on the failed interface is poisoned but gets no flush timer**, so it
stays in the RIP table with metric 16 until the link recovers (recovery re-adds it with metric 0).
**VERIFIED** `[v3.c]`.

### 13.4 Link recovery — `rip_link_recover(intf_index, ...)`

**VERIFIED** `[v3.c]`.

```
table = the RIP table of intf_index's routing instance
if RIP is not enabled on the physical interface or any subinterface: return false
check every node attached to the connected link; if any has "condition" disabled:
    write the ODB trace "link recovered but the connected node is down"; return false
for i from intf_index to intf_index + number of subinterfaces:
    if RIP interface i is Disabled: continue
    for j from -1 to number of secondary addresses - 1:     # -1 means the primary
        range = address range j of interface i
        add a metric-0 route for (mask(range.address, range.mask), range.mask,
                                  range.address) with
            permanent = interface i's triggered mode
            update_version = interface i's receive version
return true
```

Only when this returns true does `link_fail_rec` schedule a triggered update. So a link that comes
back while the neighbour node is still down produces no RIP traffic and no route change.

### 13.5 The `link_fail_rec` and `node_fail_rec` executives

`link_fail_rec`: set `current_routing_instance` from the interface's VRF (global if none), take
the instance's IP table, call `rip_link_fail` or `rip_link_recover` depending on the interrupt
type, and if it returned true call `rip_triggered_update_schedule`. **VERIFIED** `[v3.c]`.

`node_fail_rec`: call `rip_node_fail` or `rip_node_recover`. It does **not** set
`current_routing_instance` itself — both functions loop over all instances and set it as the loop
variable. **VERIFIED** `[v3.c]`.

---

## 14. Attributes

All names, types, symbol maps and defaults in this section are **VERIFIED** `[attr]`: read out of
the binary attribute block of `rip_v3.pr.m` with `strings`, then each default and each symbol
value confirmed by `xxd` at its byte offset. Doubles are IEEE-754 big-endian and were decoded by
hand. Where I write "not read by any code", that is **VERIFIED** `[v3.c]` by enumerating every
`op_ima_obj_attr_get*` call in the process and finding no call for that name.

The node attribute `RIP Parameters` is promoted from the `rip` module in the node model
(`rip.RIP Parameters`), along with `RIP Routing Table`, `RIPng Parameters` and
`RIPng Routing Table`. **VERIFIED** `[nd]`.

### 14.1 Tree shape

```
RIP Parameters                                   (compound, one child)
  Process Parameters                             (compound, N rows = N routing instances)
    Address Family                               (enum, default "IPv4 - Any")      [not read]
    Routing Instance / VRF Name                  (string, default "Global")
    Process Parameters                           (compound, one child)
      Start Time                                 (distribution string)
      Timers                                     (compound, one child)
        Update Interval                          (double, seconds)
        Route Invalid                            (double, seconds)
        Flush                                    (double, seconds)
        Holddown                                 (double, seconds)              [not read]
      Failure Impact                             (toggle)
      Network Information                        (compound)                      [not read]
      Version                                    (enum)
      Auto Summary                               (toggle)
      Default Information Originate              (compound)                      [not read]
      Send Style                                 (enum)
      Redistribution                             (compound, one child)
        Default Metric                           (int)
        Routing Protocols                        (compound, one child)
          Directly Connected | Static | BGP | EIGRP | IGRP | IS-IS | OSPF | RIP
            Redistribution                       (toggle)
            Metric                               (int)
            Route Map / Route Policy             (string)
            Route Filter                         (string)                        [not read]
            (+ per-protocol extras: BGP "Redistribution Type"; EIGRP "AS Number";
               OSPF "Process Tag", "Metric Type", "Route Match";
               IGRP "AS Number" [no DES effect]; IS-IS "Process Tag", "Source Level")
      Route Filters                              (compound, one child)
        Send Filter                              (string)
        Receive Filter                           (string)
        Routing Policies                         (compound)
          Route Map / Route Policy               (string)
          Applicable Direction                   (enum In/Out)
      Offset Lists                               (compound)                       [not read]
        Access List | Direction | Offset
      Administrative Weight                      (int)
      Administrative Weight (Prefix)             (compound)
        Administrative Weight | IP Address | Wildcard | Route Filter
  Interface Information                          (compound, one row per IP interface)
    Name | Status | Silent Mode | Advertisement Mode | Cost | Send Version |
    Receive Version | Triggered Extension | Route Filters | Offset Lists
  Subinterface Information                       (compound, one row per IP subinterface)
    same columns as Interface Information
  Aggregate Interfaces                           (compound, one row per aggregate interface)
    same columns as Interface Information
  Tunnel Interfaces                              (compound, one row per tunnel interface)
    same columns as Interface Information
```

**VERIFIED** `[attr]` for the names, the order they appear in and the nesting: `Route Filters`
has exactly the three children `Send Filter`, `Receive Filter` and `Routing Policies`, so
`Routing Policies` is a child of `Route Filters` and `Offset Lists` is its sibling under
`Process Parameters` — the two things §21 used to list as unresolved. The four interface tables
are siblings of each other directly under `RIP Parameters`; each of them carries the same ten
columns, with the two compound ones (`Route Filters`, `Offset Lists`) emitted after the scalar
ones in the binary. There is **no** `Loopback Interfaces` table anywhere in RIP's attribute tree.
**VERIFIED** `[attr]` (a `strings` scan of the whole block finds `Aggregate Interfaces`,
`Tunnel Interfaces`, `Interface Information` and `Subinterface Information`, and no loopback
table).

### 14.2 Process-level attributes

| attribute | type | symbols (value) | default | effect |
|---|---|---|---|---|
| `Routing Instance / VRF Name` | string | — | `Global` | selects the IP routing table; `Global` means the common table |
| `Start Time` | distribution string | the full OPNET distribution menu | `uniform (5, 10)` | absolute time of this instance's first regular update; an outcome ≤ 0 is replaced by 5.0 with a log entry |
| `Update Interval` | double, seconds | `30` → 30.0; minimum 0, no maximum | **30.0** | the regular-update period; no jitter. The attribute's own minimum of 0 is **not** a usable value: the reference schedules the next regular update at `now + interval`, so 0 schedules it at the current instant and the simulation livelocks. Our port validates it like `Start Time` — a value that is not positive is replaced by 30.0 with an Attribute Settings log entry (§18.12q) |
| `Route Invalid` | double, seconds | `NOT_USED` → 1e100, `180` → 180.0 | **180.0** | the route-invalid (timeout) timer |
| `Flush` | double, seconds | `NOT_USED` → 1e100, `120` → 120.0, `240` → 240.0 | **240.0** | absolute flush time; `GAR_COLL_VAL` = `Flush` − `Route Invalid` = **60.0** by default |
| `Holddown` | double, seconds | `130` → 130.0, `180` → 180.0 | **180.0** | **no effect on the simulation**; not read by any code, and its own description says so |
| `Failure Impact` | toggle | `Retain Route Table` → 0, `Clear Route Table` → 1 | **Retain Route Table** | `CLEAR_ROUTES` (§13.1) |
| `Version` | enum | `Version 1` → 1, `Version 2` → 2 | **Version 1** | the router-wide RIP version; also the resolution of the per-interface `Default` |
| `Auto Summary` | toggle | `Enabled` → 1, `Disabled` → 0 | **Enabled** | §10.3; disabling it is honoured only on a pure-RIPv2 interface |
| `Send Style` | enum | `Broadcast` → 1, `Broadcast & Multicast` → 2 | **Broadcast** | `COMPATIBILITY`; only consulted for an interface whose `Send Version` is `Version1&2` |
| `Default Metric` | int, range 0..15 | `Not Configured` → -1 | **Not Configured** | fallback redistribution metric |
| `Administrative Weight` | int, minimum 0 | 20, 90, 100, 110, 115, 120, 170, 220 | **120** | the administrative distance RIP installs routes with |
| `Network Information` | compound (column `Network`) | — | `None` | **no effect**; the attribute's own description says it does not affect simulation behaviour |
| `Default Information Originate` | compound (`Originate` toggle default `Disabled`, `Route Map` default `Not Configured`) | — | `Disabled` | **no effect**; not read. RIP in this model never originates a default route |
| `Offset Lists` | compound (`Access List`, `Direction` default `In`, `Offset` default `None`) | — | `None` | **no effect**; not read |
| `Route Filters` | compound | `Send Filter`, `Receive Filter` default `None`; `Routing Policies` rows default `<Not Set>` / `In` | `None` | router-wide inbound/outbound prefix filtering and route maps, via IP's ACL package |
| `Administrative Weight (Prefix)` | compound | `Administrative Weight` default 120, `IP Address` / `Wildcard` default `Unassigned`, `Route Filter` default `None` | `None` | per-prefix administrative distance, applied in `Rip_Support_Cmn_Rte_Table_Entry_Add`; a prefix that fails its filter is kept out of IP's table |
| `Address Family` | enum | `IPv4 - Any`, `IPv4 - Unicast` | `IPv4 - Any` | **no effect**; not read |

Per-protocol redistribution rows all share `Redistribution` (toggle, default `Disabled`),
`Metric` (int, range 0..15, with the named symbol `Use Default Metric` → **-1**, which is the
default), `Route Map / Route Policy` (default `None`) and `Route Filter` (default `None`, no
simulation effect; its own description says so). The whole `Routing Protocols` compound has
the convenience presets `None` and `All w/ Default Metric`, and each protocol row has the presets
`No Redistribution`, `Redistribute w/ Default` and an editable form. BGP adds
`Redistribution Type` (`EBGP Only` default, `IBGP and EBGP`). EIGRP and IGRP add `AS Number`
(IGRP's has no discrete-event effect). OSPF adds `Process Tag`, `Metric Type`
(`Internal` default, with `Internal`/`External`/`NSSA External` sub-selectors) and `Route Match`
(same shape). IS-IS adds `Process Tag` (default `All`, no discrete-event effect) and
`Source Level` (`Level-1-2` default, `Level-1`, `Level-2`). **VERIFIED** `[attr]`.

### 14.3 Interface-level attributes

One row per IP interface, matched to the interface **by name** through IP's
name-to-attribute-row lookup table, which is built from every interface table it finds under
`RIP Parameters` — `Interface Information`, `Subinterface Information`, `Aggregate Interfaces`
and `Tunnel Interfaces` (§14.1). It does **not** cover loopbacks, because RIP's attribute tree has
no loopback table; a loopback interface never has a row read for it at all (see the override
below). A missing row takes the default path of §4.8.

| attribute | type | symbols (value) | default | effect |
|---|---|---|---|---|
| `Name` | string | — | `N/A` | read-only; **no effect** |
| `Status` | toggle | `Enabled` → 1, `Disabled` → 0 | `Disabled` | read-only mirror of IP's `Routing Protocol(s)`; **no effect** (RIP reads IP's own setting) |
| `Silent Mode` | toggle | `Disabled` → 0, `Enabled` → 1 | **Disabled** | `Enabled` makes the interface `RipC_Mode_Listen_Only`: it receives and processes updates but sends none |
| `Advertisement Mode` | enum | `No Filtering` → 0, `Split Horizon` → 1, `Split Horizon with Poison Reverse` → 2 | **Split Horizon with Poison Reverse** | §10.2 |
| `Cost` | int, range 0..16, named symbols `1`..`5` | 1..5 | **1** | added to every metric **received** on this interface |
| `Send Version` | enum | `None` → 0, `Version1` → 1, `Version2` → 2, `Version1&2` → 3, `Default` → 4 | **Default** | §10.2; `Default` is replaced by the router `Version` while the row is read |
| `Receive Version` | enum | same five symbols | **Default** | §11.3; `Default` becomes `Version1&2` when the router `Version` is RIPv1 and `Version2` when it is RIPv2 |
| `Triggered Extension` | toggle | `Enabled` → 1, `Disabled` → 0 | **Disabled** | the interface sends only the first update and triggered updates; routes learned on it are `permanent` and never age |
| `Route Filters` | compound | as the process-level one | `None` | per-interface filters, falling back to the process-level ones |
| `Offset Lists` | compound | — | `None` | **no effect**; not read |

Overrides RIP applies on top of the row:

- a **loopback** interface is forced to `RipC_Mode_Listen_Only` with its `rec_version` set to the
  router `Version`, **instead of** reading a row: `rip_intf_table_row_read` is not called for it at
  all, so its `cost`, `advertise_mode`, `send_version`, `triggered_mode` and `filter_ptr` keep the
  zeroes the allocation left — in particular `send_version` is `RipC_None` and `cost` is 0;
- an interface IP reports as **unconnected** is forced to `RipC_Mode_Disabled` with its triggered
  mode cleared;
- an interface whose IP `Routing Protocol(s)` does not include RIP is forced to
  `RipC_Mode_Disabled`.

**VERIFIED** `[v3.c]`.

### 14.4 Simulation attributes

Two of these are declared by `rip_v3` itself, under the attribute group `Simulation Efficiency`,
and their defaults were decoded from the binary attribute block. **They are not what an
implementer would guess, and they change every number in §20.**

| attribute | type | default | symbols (value) | read by | effect |
|---|---|---|---|---|---|
| `RIP Sim Efficiency` | enum/integer | **`Enabled`** | `Enabled` → 1, `Disabled` → 0 | `rip_sim_eff_mode_determine`, once per simulation, with no "does it exist" guard | 0 = disabled; anything else enables §9.4 |
| `RIP Stop Time` | double, seconds | **65.0** | `65` → 65.0, `130` → 130.0 | same, only when efficiency is enabled | after it, no more updates are scheduled |

**VERIFIED** `[attr]` (both records decoded byte by byte: `RIP Sim Efficiency`'s default is the
symbol string `Enabled` and its symbol map is Enabled → 1, Disabled → 0; `RIP Stop Time`'s default
is the IEEE-754 double `0x4050400000000000` = 65.0 with the two symbols above), `[v3.c]` for the
reads.

So **the out-of-the-box behaviour of this model is simulation-efficiency mode**: `TIMEOUT_VAL` and
`GAR_COLL_VAL` are 1e100, no route ever ages, and the regular-update chain stops as soon as the
next update would fall at or after 65 s. With the default `Start Time` of `uniform (5, 10)` and
the default `Update Interval` of 30 s that is **two** regular updates per routing instance (around
5–10 s and 35–40 s; a third at 65–70 s is never scheduled because 65 s is not strictly less than
the stop time). Any scenario that wants ageing, flushing or steady-state update traffic has to set
`RIP Sim Efficiency` to `Disabled` explicitly. Every test in §20 states which setting it assumes.

The other simulation attributes RIP reads are declared elsewhere, not by `rip_v3`:

| attribute | type | read by | effect |
|---|---|---|---|
| `IP Routing Table Export/Import` | integer | `init` enter (once per simulation, only while the shared flag is still the "not determined" sentinel; absent ⇒ 0) | 2 ("Import") sends RIP to `import_rte_table`; it also suppresses timers and change flags inside `rip_rte_new_entry_add` |
| `RIP Configuration Log Message Limit` | integer | `rip_notification_log_init` | cap for the configuration log handles; code default **64** |
| `RIP Protocol Log Message Limit` | integer | same | cap for the protocol log handles; code default **128** |
| `RIP Results Log Message Limit` | integer | same | cap for the results log handle; code default **128** |
| `RIP Low-Level Log Message Limit` | integer | same | cap for the low-level log handles; code default **32** |

**VERIFIED** `[v3.c] [log.c]`; **VERIFIED** `[attr]` by absence that none of the four log-limit
names appears in `rip_v3.pr.m`, so each is read only where the scenario happens to define it and
otherwise the code default stands.

A defect to be aware of when matching numbers: the results and low-level limits are *tested* with
their own attribute names but *read* from the configuration attribute's value, so setting
`RIP Results Log Message Limit` or `RIP Low-Level Log Message Limit` in the real model has the
effect of setting the configuration limit. **VERIFIED** `[log.c]`. Our port should read each
attribute into its own limit; §18.12 records it.

---

## 15. Statistics

### 15.1 RIP statistics

Registered in `rip_sv_init` at begin-simulation, before any attribute is read, so they exist even
on a node where RIP is never enabled. **VERIFIED** `[v3.c]`; the node model promotes exactly these
local names. **VERIFIED** `[nd]`.

| statistic | scope | units | written when | value written |
|---|---|---|---|---|
| `RIP.Traffic Sent (bits/sec)` | local | bits/second | every `rip_send`, i.e. once per message handed to UDP | the packet's total size in bits, then 0.0 at the same time |
| `RIP.Traffic Sent (packets/sec)` | local | packets/second | same | 1.0, then 0.0 |
| `RIP.Traffic Received (bits/sec)` | local | bits/second | every `rip_receive`, i.e. once per packet taken off the input stream, **before** any acceptance test | size in bits, then 0.0 |
| `RIP.Traffic Received (packets/sec)` | local | packets/second | same | 1.0, then 0.0 |
| `RIP.Traffic Sent (bits/sec)` | **global** | bits/second | every `rip_send` | size in bits, then 0.0 |
| `RIP.Traffic Received (bits/sec)` | **global** | bits/second | every `rip_receive` | size in bits, then 0.0 |

Three facts to reproduce exactly:

- there is **no** global packets/sec statistic — only the two global bits/sec ones;
- the "impulse then zero at the same time" pair is what makes the sum-over-time collectors
  correct, and it is the convention `sim/docs/ip.md` already describes;
- the received counters include Requests, version-rejected packets and packets a non-gateway
  discards, because they are written inside `rip_receive`.

### 15.2 UDP statistics (from `rip_udp_v3`)

**VERIFIED** `[udp.c]`.

| statistic | scope | units | value |
|---|---|---|---|
| `UDP.Traffic Sent (Packets/Sec)` | local | packets/second | 1.0, then 0.0, per datagram sent |
| `UDP.Traffic Sent (Bytes/Sec)` | local | bytes/second | the datagram `length` field (8 + payload bytes), then 0.0 |
| `UDP.Traffic Received (Packets/Sec)` | local | packets/second | 1.0, then 0.0, per datagram received |
| `UDP.Traffic Received (Bytes/Sec)` | local | bytes/second | total size in bits divided by 8, then 0.0 |

Note the capitalisation difference from RIP's own names: UDP uses `Packets/Sec` and `Bytes/Sec`,
RIP uses `packets/sec` and `bits/sec`. Both spellings must be kept.

### 15.3 Convergence statistics

Registered through the routing-convergence package under protocol RIP, with one handle per node
shared by every routing instance. **VERIFIED** `[v3.c]`; the node model promotes the two local
names. **VERIFIED** `[nd]`.

| statistic | scope | units |
|---|---|---|
| `RIP.Router Convergence Duration` | local | seconds |
| `RIP.Router Convergence Activity` | local | unitless activity indicator |
| `RIP.Network Convergence Duration (sec)` | global | seconds |
| `RIP.Network Convergence Activity` | global | unitless activity indicator |

A convergence *activity event* is triggered at exactly four places, all **VERIFIED** `[v3.c]`:

1. `rip_rte_new_entry_add`, when `FIRST_UPDATE` is already false (so the initial load of connected
   routes is excluded);
2. `rip_rte_entry_update`, on the in-place update branch;
3. `rip_rte_deletion_process_start`;
4. the redistribution-withdrawal branch of `ExtRoute`.

RIP itself never writes a **duration**: it only triggers activity events, and the convergence
package derives both durations from them — the local one over the node's own window, the global
one over the whole network's. Our port has no such package yet (§22.11), so it writes the local
`RIP.Router Convergence Duration` itself at the end of the simulation and leaves
`RIP.Network Convergence Duration (sec)` unwritten rather than filling it with N copies of
N different per-node windows (§18.14.5). The two **activity** statistics are written at each of
the four sites, exactly as the reference does.

Note that site 4 is **one** event: the reference's withdrawal branch triggers it and then sets
`metric`, `route_change_flag` and `garbage_collection_started` inline — it does not call
`rip_rte_deletion_process_start`. Our fixed branch (§18.12c) does call it, so the explicit trigger
belongs to the fidelity branch only, or the withdrawal is counted twice (§18.14.4).

### 15.4 OT (Object Table) report export

`rip_rte_table_to_ot_export` is called once at the end of initialisation and then re-schedules
itself for each configured export time of the table named `RIP Routing Table`. Each export writes
one table per node named `Performance.Routing Table - RIP at <integer seconds> seconds`.
**VERIFIED** `[v3.c] [ot.c]`.

Column tags and titles **VERIFIED** `[ot.c]`:

| tag | title |
|---|---|
| `VRF Name` | VRF Name (the string `None` for the global instance) |
| `DestAddr` | Destination |
| `RouteMetric` | Metric |
| `NextHopAddr` | Next Hop Address |
| `NextHopNode` | Next Hop Node (the string `Unresolved` when the next hop maps to no node, and rows whose value is `Invalid` or `Unresolved` are treated specially) |
| `OutgoingIfc` | Outgoing Interface |

If no export time is configured for `RIP Routing Table`, nothing is opened and the function never
runs again.

---

## 16. Simulation log messages and ODB traces

### 16.1 Log handles

Created once per simulation by `rip_notification_log_init`, which is called from both `rip_v3`'s
`init` exit executive and `rip_udp_v3`'s `init` enter executive. **VERIFIED** `[v3.c] [udp.c]
[log.c]`.

| category | class | subclass | limit attribute (default) |
|---|---|---|---|
| Configuration | `RIP` | `Attribute Settings` | configuration (64) |
| Configuration | `RIP` | `Neighbor Modules` | configuration (64) |
| Configuration | `RIP` | `Routing Table Configuration` | configuration (64) |
| Configuration | `UDP` | `Neighbor Modules` | configuration (64) |
| Protocol | `RIP` | `Timeouts` | protocol (128) |
| Protocol | `UDP` | `Packet Drop` | protocol (128) |
| Results | `RIP` | `Performance` | results (128) |
| Low-level | `UDP` | `LLM Related` | low-level (32) |
| Low-level | `UDP` | `Create Local Port` | low-level (32) |
| Low-level | `RIP` | `Create UDP Receive Port` | low-level (32) |

The `RIP` / `Routing Table Configuration` handle is created and then **never written to**: no
entry-write function in the whole extracted library references it. Keep the handle if we want the
category list to match, but there is no log site behind it. **VERIFIED** `[log.c]` plus a grep of
the extracted library for the handle's name.

### 16.2 The messages

Names are the support-package entry points (what our port should name its log sites after); the
"written when" column is **VERIFIED** `[v3.c] [udp.c] [log.c]`, and the lead line of each message
body is given in our own paraphrase, not quoted.

| entry point | handle | written when | body opens with |
|---|---|---|---|
| `rip_create_udp_rcv_port_log_write(port)` | RIP/Create UDP Receive Port | the CREATE_PORT command returns anything but success; the simulation then ends | an error: the receive port could not be created on that port number |
| `udp_port_err_log_write(port)` | UDP/Create Local Port | CREATE_PORT for a port that already has a TCB | an error: the local port is already taken |
| `udp_conf_err_log_write()` | UDP/Neighbor Modules | **CREATE_PORT** with no stream index given and no stream from UDP back to the requesting application (§5.3); the simulation then ends | an error about the missing stream connection |
| `udp_llm_low_level_log_write()` | UDP/LLM Related | the LAN-model transport record cannot be created | an error about the LLM record |
| `udp_dgram_discard_log_write(port)` | UDP/Packet Drop | a datagram arrives for a port with no TCB | a symptom: a datagram for that port is being discarded |
| `udp_payload_too_large_log_write(pk id)` | UDP/Packet Drop | the payload exceeds 524216 bits | the payload is larger than a UDP datagram can carry |
| `ripx_stop_time_attr_log_write(interval, stop, new_stop, type)` | RIP/Attribute Settings | `Update Interval >= RIP Stop Time`; the stop time is raised to `2*interval + 5` | an error about the update-interval / stop-time combination |
| `rip_ip_conf_err_log_write()` | RIP/Neighbor Modules | the node has zero or several IP modules; the simulation then ends | an error: more than one IP module in the node |
| `rip_udp_conf_err_log_write()` | RIP/Neighbor Modules | the node has zero or several UDP modules; the simulation then ends | an error: zero or more than one UDP module |
| `ripx_silent_attr_log_write(type)` | RIP/Attribute Settings | after initialisation, `SILENT_PROCESS` is still enabled on a non-passive gateway, once per routing instance | a warning: no interface of this node runs the protocol actively |
| `rip_timeout_log_write(entry, RIPC_TIMEOUT_TIMER=0)` | RIP/Timeouts | the route-invalid timer of a route expires | the route-invalid timer for this route entry expired |
| `rip_timeout_log_write(entry, RIPC_GARBAGE_COLL_TIMER=1)` | RIP/Timeouts | the flush timer of a route expires, just before the route is deleted | the flush timer for this route entry expired |
| `ripx_sim_eff_log_write(type)` | RIP/Performance | efficiency mode is on, once at the end of initialisation | a symptom: no routing updates past a certain simulation time |
| `rip_clear_rte_table_log_write()` | RIP/Performance | the node recovered but no triggered update could be scheduled | a warning: the route table was cleared and nothing will be added to it |
| `rip_redist_update_not_sent_log_write()` | RIP/Performance | a redistribution event arrives after the stop time | a warning: the redistributed route will not be propagated |
| `rip_routing_instance_not_found_log_write(name)` | RIP/Neighbor Modules | a process row names a VRF the node does not have | an error naming the unknown routing instance |
| `rip_duplicate_routing_instance_log_write(name)` | RIP/Neighbor Modules | two process rows name the same instance | an error naming the duplicated routing instance |
| `rip_autosumm_misconfig_log_write(node)` | RIP/Attribute Settings | `Version` is RIPv1 and `Auto Summary` is disabled | an attribute-settings error |
| `ripx_neg_start_time_log_write(value, type)` | RIP/Attribute Settings | the `Start Time` outcome is ≤ 0; 5.0 is used instead | an attribute-settings error |
| `rip_intf_table_attr_log_write()` | RIP/Attribute Settings | a physical interface has no row in `Interface Information`; **once per node** | the row count of the interface table does not match the node's interfaces |
| `rip_subintf_table_attr_log_write(name)` | RIP/Attribute Settings | a subinterface has no row; **once per physical interface** | the same, for subinterfaces |
| `rip_small_flush_timer_msg_add(objid)` + `rip_small_flush_timer_log_write()` | RIP/Timeouts | `Flush < Route Invalid`; the garbage-collection interval becomes 0. The message accumulates one line per offending process and is written **once** per simulation, from a call interrupt scheduled at the current time and guarded by a function-level static flag. The accumulator's parameter is named for a node objid but the call site passes the **RIP module's** objid (`own_id`), so the line identifies the module, not the node. Our port accumulates the same way but writes the entry at **end of simulation**, from the lowest-numbered offending module, because "whoever reaches the check first" is not a deterministic writer in a partitioned run (§18.12p) | advice to configure the flush timer above the route-invalid timer, followed by one line per offending process |
| `rip_notification_log_init()` | — | once per simulation | creates the handles above |

**VERIFIED** `[log.h] [log.c] [v3.c] [udp.c]` — handle, call site and argument list checked for
every row by enumerating all 25 log calls in `rip_v3.pr.c` and `rip_udp_v3.pr.c`.

**Four entry points of the package have no RIP call site at all** and must not be ported as RIP
log sites:

| entry point | handle it would use | why it is not RIP's |
|---|---|---|
| `ripx_sim_eff_attr_log_write(value, type)` | RIP/Attribute Settings | declared and implemented, never called from anywhere in `~/opnet_std/std/rip/` — neither RIP nor RIPng uses it |
| `ripx_timeout_attrs_log_write(type)` | RIP/Attribute Settings | called only from `rip_ng.pr.c`, where it reports an inconsistent RIPng timer combination; `rip_v3` has no equivalent check |
| `rip_send_misconfig_log_write(node, intf)` | RIP/Attribute Settings | declared (twice) and implemented, never called |
| `rip_local_port_attr_log_write(port)` | — | declared only; no implementation call site |

`ripng_missing_row_under_rip_intf_tbl_log_write(name)` is RIPng's analogue of
`rip_subintf_table_attr_log_write` and also writes to RIP/Attribute Settings. **VERIFIED**
`[log.h] [log.c] [v3.c] [udp.c] [ng.c]`.

### 16.3 ODB trace tags

**VERIFIED** `[v3.c] [udp.c]` — ten distinct tag strings, from the four macros in the header block
plus every inline test (16 call sites in `rip_v3.pr.c`, one in `rip_udp_v3.pr.c`).

| tag | what it prints |
|---|---|
| `rip_route_table` (or `rip`) | the whole RIP route table, entry by entry |
| `rip_rte_table` | a second, undocumented alias accepted *only* by the route-table dump, alongside `rip_route_table`; it is not part of any of the four header macros |
| `rip_send` (or `rip`) | each outgoing RIP packet with its destination and entry set |
| `rip_receive` (or `rip`) | each incoming RIP packet with its source |
| `rip_failure_recovery` (or `rip`) | node and link failure/recovery decisions |
| `rip` | on its own, the umbrella tag of the four macros above; also tested on its own in the interface-table loop, where it reports an interface whose routing instance has no RIP process |
| `rip_ot` | OT file open, export and close |
| `ip_redist` | the redistribution add/update/withdraw decisions (IP's tag, used by RIP in all three `ExtRoute` branches) |
| `udp` | tested in **both** modules: in `rip_udp_v3` for the command/datagram trace, and in `rip_v3` itself around the CREATE_PORT command |
| `per_prefix_distance` | the per-prefix administrative-weight parse |

In our engine `op_prg_odb_ltrace_active` is always false (`sim/docs/process-kp-coverage.md`), so
these paths are dead by construction; keep them behind the same tag names so that a future
debugger can switch them on.

---

## 17. RIPng (`rip_ng`) — scope note

**RIPng belongs to a later IPv6 wave and is out of scope for this module.** Recorded here so that
the next wave does not have to rediscover the shape.

- `rip_ng` is a **child process** of `rip_v3`, created in the `init_rte_table` exit executive only
  when IP reports IPv6 active on the node, and invoked immediately after creation. **VERIFIED**
  `[v3.c]`.
- `rip_v3` forwards to it: every stream packet whose UDP source port is **521**, and every failure
  or recovery interrupt (as a bare invocation with no argument). Both the `wait` and the `idle`
  exit executives do this. **VERIFIED** `[v3.c]`.
- `rip_ng` has **2 states**, `init` (forced) and `wait` (unforced), and does all its work in
  transition actions rather than state executives: `init → wait` runs the table initialiser, and
  `wait` has seven self-loops. **VERIFIED** `[ng.c]`.

| order | condition | action |
|---|---|---|
| 0 | `OUTPUT_PROCESSING` | output processing |
| 1 | `REQUEST` | request handling |
| 2 | `EXT_ROUTE` | redistribution indication handling |
| 3 | `ROUTE_TIMERS` | route-timer expiry handling |
| 4 | `RESPONSE` | response handling, with the source address, source port and packet as arguments |
| 5 | `FAIL_REC` | failure/recovery handling, with the interrupt type as the argument |
| 6 | default | nothing |

- RIPng's constants mirror RIP's with its own names: request 1, response 2, infinity 16, port
  **521**. Its route entry is keyed by an `IpT_Dest_Prefix` and carries an `InetT_Address` next hop
  plus an explicit `intf_index`. **VERIFIED** `[ng.h]`.
- It has its own packet format `ripng_message2` (same three-field shape as `rip_message2`), its own
  ICI `ripng_timer_event_ici` (one field, `dest prefix`, a structure), and its own node attributes
  `RIPng Parameters` and `RIPng Routing Table`. **VERIFIED** `[pk] [ici] [nd]`.
- Its log messages share RIP's handles and are selected by the `RipT_Type` argument, so the class
  string becomes `RIPng`. **VERIFIED** `[log.c]` (the two-element type-name array).

---

## 18. Deliberate simplifications versus RFC 1058 / RFC 2453

Each item says what the RFC asks for and what the model does, and whether our port should copy the
model (fidelity) or deviate (with a switch).

**18.1 No Request processing and no Request generation.** RFC 2453 §3.9 requires a router to
answer a Request, including the whole-table request (one entry, AFI 0, metric 16), and §3.9.1
lets a starting router ask for the table. The model never builds a Request and its `request`
state is empty. Copy the model; a NetLab switch `rfc rip requests` may add it later.
**VERIFIED** `[v3.c]`.

**18.2 A received Request leaks.** The `request` state neither answers nor destroys the packet.
Our port must destroy it (otherwise ASan fails the build). Deviation, unconditional.
**VERIFIED** `[v3.c]`.

**18.3 No authentication.** RFC 2453 §4.1 defines the RIPv2 authentication entry (AFI 0xFFFF) and
RFC 4822 adds keyed MD5. The model has no authentication attribute, no authentication field and no
authentication code anywhere. **VERIFIED** by absence in `[attr] [pk] [v3.c]`. Copy the model.

**18.4 No Address Family Identifier on the wire.** Entries carry no AFI, so the model cannot
express the "all routes" request entry or an authentication entry. Copy the model's sizes; §6.2
gives an RFC-compatible encoding if we ever need byte fidelity.

**18.5 Version is per entry, not per message.** The 24-bit `header` field is never written; the
receiver takes the version from entry 0 only. A mixed-version message is impossible to represent
faithfully. Copy the model, and keep `update_version` on each entry so the arithmetic matches.
**VERIFIED** `[pk] [v3.c]`.

**18.6 `route_tag` is a version marker, not a route tag.** RFC 2453 §4.2 makes the route tag an
opaque value preserved across the RIP domain and intended for carrying EGP/BGP information. The
model overwrites it with 0 for a RIPv1-sourced entry and 1 for a RIPv2-sourced entry, ignores the
tag argument passed to `rip_rte_new_entry_add`, and never matches on it. So **route tagging is
not modelled**. Copy the model. **VERIFIED** `[v3.c]`.

**18.7 No jitter on the regular update timer.** RFC 2453 §3.8 asks for the 30-second timer to be
offset by a small random amount (the usual implementation is ±4.5 s) to prevent synchronisation.
The model fires exactly every `Update Interval` seconds and de-synchronises routers only through
the random `Start Time` (`uniform (5, 10)` by default). Copy the model — our acceptance tests
depend on the exact times — and record it as the biggest single behavioural difference from a real
RIP implementation. **VERIFIED** `[v3.c]`.

**18.8 The garbage-collection interval defaults to 60 s, not 120 s.** RFC 1058 §3.3 and RFC 2453
§3.6 use 120 s. OPNET exposes the absolute `Flush` time (240 s) and subtracts `Route Invalid`
(180 s). Copy the model, and expose `Flush` rather than the interval so the numbers line up.
**VERIFIED** `[attr] [v3.c]`.

**18.9 No holddown.** The `Holddown` attribute exists, defaults to 180 s, and is not read. The
only thing resembling holddown is the 1-to-5-second triggered-update delay plus the
one-pending-triggered-update rule. Copy the model; keep the attribute so configurations load.
**VERIFIED** `[attr] [v3.c]`.

**18.10 The interface cost is applied on receive.** RFC 2453 §3.9.2 adds the cost of the link the
update *arrived on*, which is what the model does — but real implementations expose it as
`ip rip metric-offset`/`offset-list` on either direction, and the model's own `Offset Lists`
attribute (which would give the outbound direction) is not read. So only the inbound direction
exists. Copy the model. **VERIFIED** `[v3.c] [attr]`.

**18.11 No equal-cost multipath inside RIP.** One entry and one next hop per prefix; an equal-cost
alternative is only adopted through the half-timeout heuristic. RFC 2453 does not require ECMP, so
this is RFC-conformant but differs from Cisco's default of up to four RIP paths. Copy the model.
**VERIFIED** `[sup.c] [v3.c]`.

**18.12 Defects in the real model that our port should fix, with the fidelity switch named.**
All **VERIFIED** `[v3.c]` / `[log.c]` as cited earlier.

| # | defect | our behaviour |
|---|---|---|
| a | `rip_route_install` hands IP the **classful default mask** of the destination instead of the route's own mask, so a re-installed subnet route gets the wrong prefix length | use the entry's mask; switch `opnet rip install mask` to restore |
| b | `rip_route_install` dereferences the looked-up entry without a null check | return failure when there is no entry |
| c | the redistribution-withdrawal branch of `ExtRoute` sets `garbage_collection_started` but schedules **no flush timer** and does not update IP's entry, so the poisoned route is advertised with metric 16 forever | schedule the flush timer and update IP, as `rip_rte_deletion_process_start` does; switch `opnet rip redist withdraw` to restore |
| d | case B of the response loop computes the RIPv1 mask from `iface_ptr`, a local that is initialised to nil and never assigned, so the mask is always the classful default mask of the destination instead of the receiving interface's mask | use the receiving interface |
| e | case B of the response loop compares against the **raw advertised** metric instead of the interface-adjusted one | keep the model's comparison (it is observable) and document it; no switch |
| f | `rip_support.ex.c` as shipped names two route-entry members that the shipped header does not declare, so that translation unit cannot compile against this header — the extracted sources are from two different revisions | not applicable; noted so a reader does not look for those members |
| g | the results and low-level log limits are read from the configuration attribute's value | read each attribute into its own limit |
| h | a packet that arrives while the process is parked in `idle` is dequeued and leaked | destroy it |
| i | `ROUTE_TIMERS` is the negation of the output codes rather than a test for 10002 | test the code explicitly; treat anything else as a model error |
| j | on a node that is neither a gateway nor passive-RIP, the end of `rip_init_rte_table` frees the start-time array and the routing-instance-valid array although neither was ever allocated (both allocations live inside the gateway branch) | allocate nothing and free nothing on that path |
| k | the `wait` and `idle` exit executives hand a packet whose UDP source port is 521 to the RIPng child **without** testing `ripng_child_process_created`, although the failure/recovery branch right beside them does test it | test the flag on both paths and destroy the packet when there is no child |
| l | the per-entry mask of the response loop is destroyed only on the heuristic branch, where for a RIPv2 update it aliases the received update set's own address object (§11.4 note 9) | own the mask explicitly: copy for RIPv2, free on every path |
| m | the four log-limit simulation attributes are read with `op_ima_sim_attr_exists` guards but are not declared by `rip_v3`'s attribute interface at all, so in a scenario that does not define them the code defaults are the only values (§14.4) | declare all four, with the code defaults as their defaults |
| n | the received metric is added to the interface `Cost` as two plain `int`s and clamped afterwards (§8.2), so an advertised metric near `INT_MAX` is signed-integer overflow — undefined behaviour on the ordinary receive path, and the wrapped negative result then wins every comparison of the response loop | range-check the decoded metric to 0..16 as it leaves the wire (§6.2) and saturate the addition in 64 bits; no switch, because the two agree for every metric the protocol can carry |
| o | a route learned from a neighbour can end up with **metric 0** — an advertised 0 (which is what a connected route is advertised with) on an interface whose `Cost` is 0, the one in-range value of §14.3 that allows it. `rip_rte_entry_is_directly_connected` then treats someone else's subnet as directly connected, `rip_rte_new_entry_add` gives it no timer at all, and the node re-advertises it at metric 0 | floor a learned metric at 1 (§8.2); the classification predicate itself stays the reference's |
| p | the once-per-simulation small-flush log entry (§16.2) is guarded by a function-level static flag, so which process writes it — and therefore whose module name the entry carries — is "whoever reaches the check first". In a single-threaded reference that is at least reproducible; in a partitioned run it is a cross-partition read-modify-write and the attribution, and with an interleaving the count, depend on the thread schedule | accumulate the offenders under a lock during initialisation and write the single entry at end-of-simulation from the lowest-numbered offending module, listing every offender; deterministic for any partitioning and any thread count |
| q | `Update Interval` is taken verbatim and its documented minimum of 0 schedules every regular update at the instant the previous one fired, which livelocks the run (§14.2) | replace a non-positive value by 30.0 with an Attribute Settings log entry, mirroring the `Start Time` rule |
| r | `rip_regular_update_schedule` overwrites `REGULAR_UPDATE_TIMER` without cancelling it, so a second call leaves two regular-update chains running. `rip_node_recover` is such a call, and our IP relays every node recovery whether or not the node had failed, so one stray recovery doubles the update rate for the rest of the run | cancel before scheduling; harmless on the `output` path, where the handle has already been cleared |
| s | `rip_rte_new_entry_add` inserts over an existing entry for the same prefix without cancelling that entry's pending route-invalid or flush timer. In the reference the ptree node is reused rather than destroyed, so the exposure is ours (the timer handle dies with the value), but the orphaned event is a defect either way: it fires later, finds the entry that replaced it, and poisons or flushes a healthy route | cancel the replaced entry's event before the insert, and hand its next hop to the FIB install so the prefix never keeps two hops |

**18.13 Things RIP cannot do in this model at all.** Only one RIP process per node (the
process id is built with the "no multiple processes" marker, and RIP is skipped in its own
redistribution table). No default-route origination (`Default Information Originate` is not read).
No `Network Information` statement — which interfaces run RIP comes from IP's per-interface
`Routing Protocol(s)`, not from a network list. No metric offsets on output. No route tags. No
authentication. No RIPv2 next-hop advertisement except when the stored next hop happens to be
inside the outgoing interface's own subnet. **VERIFIED** `[v3.c] [attr]`.

**18.14 Defects of this port that the three reviews of it found.** Divergences from the reference
that were *not* deliberate; the behaviour described in the right-hand column is what the module
does now, and each one has a regression test.

| note | what this port did wrong | fixed to |
|---|---|---|
| 18.14.1 | `rip_rte_deletion_process_start` assigned `entry->next_addr = IPC_ADDR_INVALID`. The reference passes the invalid address only as the new next-hop argument to `Ip_Cmn_Rte_Table_Entry_Update` (§9.3) | leave `next_addr` alone and override the next hop on the FIB install only, so a RIPv2 poison-reverse advertisement still carries the learned gateway and `next_gateway_same` still matches |
| 18.14.2 | the poisoning of a redistributed entry went through the ordinary FIB install, creating a RIP-owned entry pointing at `IPC_ADDR_INVALID` for a prefix §8.5 says RIP must never install (and the flush then removed it again) | `fib_install`/`fib_withdraw` and the install callback all refuse an entry whose `intf_rcvd` is negative — the redistributed marker of §12.2 |
| 18.14.3 | `rip_rte_entry_update`'s `should_add` probe dropped the administrative distance §8.7 names, so a prefix another protocol owns at a better distance looked like "RIP already has it" | probe at RIP's own distance |
| 18.14.4 | the redistribution-withdrawal branch triggered a convergence-activity event and then called `rip_rte_deletion_process_start`, which triggers another: §15.3 site 4 was counted twice on the default path | the explicit trigger belongs to the fidelity branch only |
| 18.14.5 | `RIP.Network Convergence Duration (sec)` was written with the node's own convergence window, once per node, turning a network-wide statistic into N unrelated samples | the global duration is left to the convergence package (§15.3, §22.11) and is unwritten until it exists |
| 18.14.6 | `rip_link_recover` returned false for a `RipC_Mode_Disabled` interface. The reference skips such a subinterface inside its loop and still returns `OPC_TRUE`, so the triggered update is scheduled (§13.4) | skip the route restoration, report the status change |
| 18.14.7 | the RIPv1 compatibility copy wrote mask 0.0.0.0. §10.5's `rip_compatibility_send` writes `IPC_ADDR_INVALID`, unlike the three main RIPv1 paths | write the sentinel; the suite's acceptance 36/37 case was pinning the wrong value |
| 18.14.8 | a connected route restored by **node or link recovery** was added with `permanent = false`. Both recovery sites of the reference pass the interface's `Triggered Extension` flag as that argument; only the initial load of `rip_init_rte_table` passes false (§13.2, §13.4) | `add_connected_route` takes the flag, and the two recovery sites pass `rec.triggered_mode` |
| 18.14.9 | `RipRouteTable::entries()` re-searched the prefix tree once per entry and allocated a second vector, on the path the advertisement loop runs once per interface per update; `RipHooks`/`RipState::record_history` defaulted to true, so a production node retained a copy of every message it sent; and the two per-event Timeouts log sites formatted their message before the limit test | one traversal, shared across the whole broadcast; the histories are opt-in from the test harness; the call sites test `log_full` first. No behaviour change in any of the three |

---

## 19. How this plugs into the existing NetLab modules

### 19.1 Module layout

A new module `sim/modules/rip` (library `netlab_rip`, namespace `netlab::rip`) with one process
model and no C++ class that touches the kernel directly, exactly as `sim/docs/ip.md` describes for
the IP processes:

| our model name | class | spec | role |
|---|---|---|---|
| `rip_v3` | `RipV3` | §3, §4 | the whole protocol |

No second process. RIPng is a later wave (§17); when it comes it is a child model `rip_ng`
created by `RipV3`, so `RipV3` must already keep the `ripng_child_prohandle` and
`ripng_child_process_created` state variables and the two forwarding sites of §4.11 and §4.19,
even while they are unreachable.

`register_models(Network&)` registers `rip_v3`, the packet format `rip_message2` and nothing else:
`udp_command_v3` belongs to the `udp` module and `ip_ext_route` to `ip`.

### 19.2 Node layout (`sim/docs/netmodel.md` §4, `sim/docs/ip.md`)

Four modules per RIP router, with these streams:

```
rip  --(rip_to_udp)-->  udp  --(udp_to_ip_encap)-->  ip_encap  --(ip_encap_to_ip)-->  ip
rip  <--(udp_to_rip)--  udp  <--(ip_encap_to_udp)--  ip_encap  <--(ip_to_ip_encap)--  ip
```

`RipV3` must **discover** both the UDP module and the stream indices through the process registry
(`oms_pr_process_discover` with `protocol == "udp"`), not take them from a constant: that is what
the real model does (§1) and it is what lets a node model be rewired without touching RIP.
`sim/docs/apps.md`'s UDP module already registers itself under `protocol = "udp"`, so no change is
needed there — but see §19.4 for the port-command semantics it must support.

### 19.3 The IP side (`sim/docs/ip.md`, "What the wave-4 routing protocols use")

RIP is exactly the protocol shape `routing_api.hpp` was built for, and the wiring is already
specified there. Concretely:

1. **Wake-up.** `ip_dispatch` sends RIP a remote interrupt with code 0 ("operate") once the
   interface table, the connected routes and the static routes exist; code 1 means the table will
   be imported. Those are precisely the `IP_NOTIFICATION` and `IMPORT_TABLE` conditions of §3.1,
   and `ip.md` already says the wake-up goes to the single process registered under the name
   `rip` for every interface that sets the RIP bit of `Routing Protocol(s)`. **Nothing new is
   needed.** The `IP Routing Table Export/Import` simulation attribute must exist and default to
   0 so the `IP_NOTIFICATION` condition is reachable.
2. **Attach.** `RouteApi::attach(node)` in the `init_rte_table` enter executive, replacing
   `ip_support_module_data_get`. `interfaces()` gives §4.6's loop its interface table.
3. **Install and withdraw.** `install(RouteSpec)` with `proto = rip`, `source_id = 0` (RIP has one
   process per node, §12.1), `admin_distance` from the `Administrative Weight` attribute and
   `metric` the RIP metric; `withdraw(prefix, proto, source_id)` for the flush timer and the
   failure paths; `Ip_Cmn_Rte_Table_Entry_Update` maps to an `install` of the same prefix with the
   new next hop and metric (our FIB replaces the owner's entry in place), which is what keeps the
   single-event-per-change property of §8.7.
4. **The install hook.** `set_install_hook(rip, 0, hook)` is `rip_route_install` (§8.9) — our
   version with the two fixes of §18.12a/b. It must not touch process state, because IP calls it
   inside IP's own event.
5. **Failure and recovery.** `subscribe_events(module)` gives the observer codes −9001..−9004,
   which are the four cases of §13: −9001 interface/link down, −9002 interface/link up, −9003 node
   down, −9004 node up. `last_event()` supplies the interface index that §4.11 recovers by
   scanning for the failed link objid, so our port does **not** need `op_id_to_type` or
   `op_topo_assoc`: the index arrives with the event. Keep the "is the far node also up?" test of
   §13.4 — `ip.md` does not provide it, so RIP must ask the netmodel whether every node attached
   to the link is enabled.
6. **Redistribution in.** `ip.md` offers `set_redistribution_sink(proto, source_id, sink)`, which
   is called for every ADD/UPDATE/WITHDRAW the FIB makes. That is our replacement for the −100
   process interrupt plus the `ip_ext_route` ICI: the sink's argument carries the same three things
   RIP reads (the table, the entry, the kind), so `ExtRoute` becomes the sink body. The sink is
   called inside IP's event, and RIP's `ExtRoute` schedules a triggered update and writes
   statistics — both are legal from a nested invocation, but the port must set
   `current_routing_instance` before using any shorthand, as §4.15 does.
7. **Redistribution out.** Nothing to do: installing into the FIB with `proto = rip` is what makes
   RIP's routes visible to the other protocols' sinks (§12.3). The route-map match/alter callbacks
   of §12.1 need an equivalent registration point; `ip.md` does not have one yet, so until it does,
   route maps applied *to RIP routes by another protocol* are out of scope and must be listed as a
   gap in `sim/docs/rip.md`.

### 19.4 The UDP side

RIP needs three things from our `udp` module (`sim/docs/udp.md`, `sim/docs/apps.md`):

- a **CREATE_PORT command** delivered as a forced remote interrupt with code 1, reading
  `local_port` and `strm_index` from a `udp_command_v3` ICI and writing `status` back into the
  *same* ICI during the nested call (§5.3). The synchronous status-through-the-ICI idiom is
  already supported by our `op_intrpt_ici_mut` (`sim/docs/process-kp-coverage.md`, "the
  installer's live ICI during a synchronous delivery, for the force_remote status idiom").
- the **stream discovery inside CREATE_PORT**: because `UDPC_STRM_INDEX_UNSPEC` is 0 and RIP never
  writes `strm_index` on the command, UDP must look up the stream from itself back to the
  requesting module, take that stream's source index as the TCB's delivery stream, and write it
  into the ICI. Without it RIP's updates are delivered on stream 0 by accident rather than by
  construction, and a node model with a different stream layout breaks. Our netmodel already has
  the stream-by-module-pair lookup this needs (`oms_tan_neighbor_streams_find`'s equivalent,
  §19.6).
- the `udp_command_v3` ICI format with the 14 fields and defaults of §7.1, including the
  `strm_index` field being overloaded as the **outgoing interface index** on a send.
- the multicast branch of §5.4: for destination port 520 or 521 with a multicast destination, set
  `multicast_major_port` to that interface index in the `ip_encap_req_v4` / `inet_encap_req` ICI,
  so that IP transmits the RIPv2 update on exactly one interface. Our IP already has the
  equivalent escape hatch — `ip.md` documents `out_intf_index` in `ip_encap_req_v4` — so the
  simplest faithful mapping is: RIP sets `strm_index`, UDP copies it into `out_intf_index` for a
  multicast RIP/RIPng destination, and IP bypasses the lookup. That differs from OPNET's field
  name but not from its behaviour; record it as a deviation in `sim/docs/rip.md`.

### 19.5 The process engine side

Everything RIP needs from `sim/docs/process.md` exists: a static FSM table with named executives
and conditions, unforced/forced states, self interrupts with a code, event state on a self
interrupt, forced remote interrupts, forced packet sends, module-shared memory, the process
registry, statistics, and `op_dist_*` on the per-process stream.

### 19.6 `op_*` KPs the process module does not have yet

Checked against `sim/docs/process-kp-coverage.md` as of this writing.

**Blocking — RIP cannot be written 1:1 without these:**

| KP | current status | why RIP needs it |
|---|---|---|
| `op_ev_state` | **unimplemented** ("state travels with the event, not the handle") | `rip_event_delete` frees the heap event state of a *cancelled* event by fetching it from the handle. Without it every cancelled timer leaks its `RipT_Intrpt_State`. Either implement it, or change the contract so the engine owns the state and frees it on cancel — but then `op_ev_state_install`'s note must say so, and the spec of §2.8 must be re-marked |
| `op_ima_obj_svar_get` | **unimplemented** (30 call sites in the real library) | `rip_init_ip_attrs_get` reads IP's `passive_rip` state variable through it. The alternative is a `RouteApi::passive_rip()` accessor on the IP side; either way something must be added, because the value decides whether a non-gateway node runs RIP at all (§4.6, tests 8 and 9) |

**Needed only for cosmetics (safe to leave unimplemented, but the call sites exist):**

| KP | status | RIP's use |
|---|---|---|
| `op_pk_format_print_proc_set` | unimplemented | registers the printer for the `routing information` field (§4.4) |
| `op_ici_format_print_proc_set` | unimplemented | `rip_udp_v3` registers one for `rem_addr` (§5.1) |

**Partial, and good enough:** `op_dist_load` is partial but has `uniform`, which is the only
distribution RIP loads directly; the `Start Time` string goes through our
`op_dist_load_from_string`, which is already present. `op_ev_pending` and `op_ev_cancel` are
partial only across partitions, and all of RIP's timers are its own self interrupts, so they are
exact here. `op_prg_odb_ltrace_active` is always false, which makes all eight trace blocks of
§16.3 dead code — keep the tags.

**Not `op_*` at all, but package functions RIP leans on that we must provide somewhere:**

| real package function | our home |
|---|---|
| `oms_ptree_*` (create/add/remove/lookup/entry access by index/size/clear) | `netaddr::Ipv4PrefixTable` already does longest-prefix and exact-prefix lookup (`sim/docs/netaddr.md`); it must also offer **stable index-ordered iteration**, because §10.2 walks the table by index and the advertised entry order is observable |
| `oms_routing_convergence_register` / `_event_trigger` | new: a small convergence-statistics helper, shared with OSPF (`spec-ospf.md` §14 registers the same four names under its own protocol). Put it in `results` or in a new `convergence` module, not in `rip` |
| `oms_pr_process_discover` / `oms_pr_attr_get` / `oms_pr_attr_set` | the process registry in `netmodel` (already used by `ip_encap`) |
| `oms_tan_neighbor_streams_find` | netmodel stream lookup by module pair (already used by `ip_encap`, `sim/docs/ip.md`) |
| `oms_dist_load_from_string` | `op_dist_load_from_string` (present) |
| `Oms_Ot_*` (OT report writer) | out of scope; §15.4 is documented and not implemented. Our equivalent is a `results` table write |
| `Ip_Acl_*`, `Ip_Rte_Map_*` | out of scope (`ip.md` "Known gaps" lists ACL/policy routing as absent). §10.6, §11.4 and §12.1 degrade to "no filter configured", which is the default anyway |
| `Ip_Address_Multicast_Register` | needed for RIPv2: IP must accept a (group, interface, port) registration so 224.0.0.9 is received. `ip.md` lists multicast as a known gap, so for the first cut RIPv2 receive must work through the broadcast/`out_intf_index` path and the gap must be recorded |

### 19.7 Determinism

RIP draws randomness exactly twice: the `Start Time` outcome (once per routing instance, during
initialisation) and the triggered-update delay (once per scheduled triggered update). Both must
come from the RIP process's own stream through `op_dist_*`, and the triggered-update draw happens
inside `rip_triggered_update_schedule` **only when an event is actually going to be scheduled**
— the real model draws before testing the stop time, so the draw happens even when the event is
then suppressed. That ordering is observable in the RNG stream and must be copied:

```
if silent or FIRST_UPDATE or already pending: no draw at all
else: draw, then test the stop time, then maybe schedule
```

**VERIFIED** `[v3.c]` (the draw precedes the stop-time test).

Everything else must be order-stable: the interface loop is by ascending interface index, the
entry loop is by prefix-tree index, the routing-instance loops are by ascending index, and the
log and statistic writes follow those orders. No unordered container may reach a result.

### 19.8 Documentation to add

A new `sim/docs/rip.md` describing the code (processes, data model, configuration structs,
statistics, tests, known gaps), pointing at this file as the behaviour contract — the same shape
as `sim/docs/ip.md`. Its "known gaps" list must at least carry: no ACL/route-map filtering, no OT
export, no VRF, no RIPng, multicast receive via the `out_intf_index` path, and the nine fixed
defects of §18.12.

---

## 20. Acceptance tests

Each test names the exact expected number. Two standard topologies are used.

**S1** — `H1 — R1 — R2 — H2`, point-to-point links, zero propagation delay unless stated:

| node | interface | index | address |
|---|---|---|---|
| R1 | to H1 | 0 | 10.0.1.1/24 |
| R1 | to R2 | 1 | 10.0.2.1/24 |
| R2 | to R1 | 0 | 10.0.2.2/24 |
| R2 | to H2 | 1 | 10.0.3.1/24 |

**S2** — S1 extended with `R3` behind R2: R2 interface 2 = 10.0.4.1/24, R3 interface 0 =
10.0.4.2/24, R3 interface 1 = 10.0.5.1/24.

Unless a test says otherwise: every router interface runs RIP, all attributes are at their §14
defaults, `Start Time` is pinned to `constant (7.0)` so the times are exact, and
**`RIP Sim Efficiency` is set to `Disabled`**.

That last one is not a default — §14.4 shows that the model ships with `RIP Sim Efficiency`
`Enabled` and `RIP Stop Time` 65.0 s, which switches both route timers to 1e100 and stops the
update chain at 65 s. Every timing, statistic and ageing test below is written for the disabled
setting and would read differently at the shipped default; tests 64–66 are the ones that use the
enabled setting, and test 0 pins the default itself.

**Attributes and initialisation**

0. The two simulation attributes `rip_v3` declares read back at their shipped defaults:
   `RIP Sim Efficiency` = `Enabled` (1) and `RIP Stop Time` = 65.0 s. With **nothing else
   configured** on S1 (so `Start Time` at its own default `uniform (5, 10)`), each router therefore
   sends exactly **2** regular updates per interface — the one at its start time and one
   `Update Interval` later — schedules **0** route timers, and writes exactly **1** Results log
   entry for the efficiency warning. The third update is never scheduled because its time is not
   strictly less than 65.0.
1. Reading an unconfigured RIP process yields `Update Interval` 30.0 s (minimum 0, no maximum),
   `Route Invalid` 180.0 s, `Flush` 240.0 s, derived garbage-collection interval **60.0 s**,
   `Holddown` 180.0 s (unused), `Version` 1, `Auto Summary` enabled, `Send Style` 1,
   `Failure Impact` 0, `Administrative Weight` 120, `Default Metric` −1 (`Not Configured`,
   range 0..15), `Start Time` the string `uniform (5, 10)`.
2. An interface row left at its defaults resolves to `cost` 1, `advertise_mode` 2,
   `operational_mode` 1 (Active), `send_version` 1 (from `Version` 1), `rec_version` 3
   (`Version1&2`), `triggered_mode` false.
3. With router `Version` 2, a default interface row resolves to `send_version` 2 and
   `rec_version` 2.
4. An interface with **no** row at all resolves to the same values as test 2. Missing rows for
   *physical* interfaces produce exactly **1** Configuration/`RIP`/`Attribute Settings` log entry
   per node however many are missing (one shared flag); missing rows for *subinterfaces* produce
   one entry **per physical interface** (the flag is cleared at the top of each physical
   interface), so a node with two physical interfaces each missing two subinterface rows writes
   **1 + 2 = 3** entries.
5. `Flush` 100 with `Route Invalid` 180 gives a garbage-collection interval of exactly 0.0 and
   exactly **1** Protocol/`RIP`/`Timeouts` log entry for the whole simulation, regardless of how
   many nodes are misconfigured.
6. A `Start Time` whose outcome is −3.0 is replaced by exactly 5.0 and writes exactly **1**
   Attribute Settings log entry.
7. `IP Routing Table Export/Import` = 2: RIP ends in `import_rte_table`, sends **0** messages,
   schedules **0** timers, and no route entry has its change flag set.
8. A non-gateway node that is not passive-RIP parks in `idle` (not `wait`), because
   `ip_iface_table_size` is never assigned on that path: RIP table size **0**, **0** messages
   sent, **0** timers. It still binds UDP port 520, so every RIP update addressed to it is
   delivered, counted by `RIP.Traffic Received (packets/sec)` and **then leaked by the real
   model**; our port destroys it instead (§18.12h), so the test asserts "counted once, and no
   packet still alive at end of simulation".
9. A passive-RIP host: its connected routes are in the RIP table and — matching the model — it
   **does** send updates on every interface, with **0** "missing row" log entries.

**Message format and size**

10. A response carrying `n` entries has RIP-packet total size exactly `32 + 160 n` bits, UDP
    datagram `96 + 160 n` bits, and the UDP `length` field `12 + 20 n` bytes. For `n` = 2: 352,
    416 and 52.
11. The receive path parses exactly `n` entries from a packet of total size `32 + 160 n` bits.
12. A table with 60 advertisable entries on one address range produces exactly **3** messages,
    with 25, 25 and 10 entries and sizes 4032, 4032 and 1632 bits.
13. A triggered update whose table has **0** entries with the change flag set produces exactly
    **0** messages (the empty packet is destroyed, not sent).
14. `command` is 2 in every message RIP sends; the 24-bit `header` field is never written.

**Timers**

15. S1, `Start Time` `constant (7.0)`, run to 600 s: regular updates fire at exactly
    7, 37, 67, …, 577 — **20** of them. The 21st would be at 607.
16. Every gap between consecutive regular updates is exactly 30 s, to the picosecond
    (30 000 000 000 000 ps). There is no jitter.
17. A route last refreshed at `t0` with no further updates: at exactly `t0 + 180` its metric
    becomes 16, its flush timer is pending at `t0 + 240`, a triggered update is scheduled in
    `[t0+181, t0+185]`, and **1** Timeouts log entry is written. At exactly `t0 + 240` a **second**
    Timeouts entry is written and the entry leaves both the RIP table and the FIB. RIP table size
    drops by one at `t0 + 240`, not at `t0 + 180`.
18. With the neighbour sending regular updates every 30 s, the route never expires: over a 1000 s
    run the RIP table size is constant and **0** Timeouts entries are written.
19. Three route changes at `t`, `t + 0.1` and `t + 0.2` produce exactly **1** triggered update
    message per Active address range, fired once, at `t + U` with `U` in [1, 5].
20. A regular update that fires while a triggered update is pending cancels it. With exactly one
    route change at `t` = 33.0 s and the next regular update at 37.0 s: if the drawn delay `U`
    puts the triggered update at or after 37.0 (that is, `U >= 4`), the triggered update never
    fires and the run's message count per interface is exactly **20**; if `U < 4` it fires once
    and the count is exactly **21**. The pending timer is cancelled inside the regular update's
    own event, *after* the message has been broadcast and before the next regular update is
    scheduled — the order of §4.12, which is observable in the event trace.
21. A route change before the start time schedules **0** triggered updates; the first message is
    the regular update at exactly 7.0 s and it carries the whole table.

**Metrics**

22. S1 after both routers' first regular update: R1 has 10.0.3.0/24 with metric **1**, next hop
    10.0.2.2, outgoing interface index 1; R2 has 10.0.1.0/24 with metric **1**, next hop 10.0.2.1.
    Both appear in the FIB with administrative distance 120.
23. S2 after convergence: R1 has 10.0.5.0/24 with metric **2**; R3 has 10.0.1.0/24 with metric
    **2**.
24. With R1 interface 1 `Cost` = 3: R1 learns 10.0.3.0/24 with metric **3** while R2 still learns
    10.0.1.0/24 with metric **1**. The asymmetry is the point — the cost is applied by the
    receiver.
25. A neighbour advertising metric 15 for an unknown prefix on a cost-1 interface computes 16: the
    RIP table size does **not** change and **0** triggered updates are scheduled. Advertising 14
    computes 15 and the entry is created.
26. A neighbour that is the current next hop advertising metric 16 for a known route: the entry's
    metric becomes 16, `garbage_collection_started` becomes true, a flush timer is pending at
    `now + 60`, the change flag is set, exactly **2** convergence activity events are triggered
    (§22.12 — `rip_rte_entry_update` and `rip_rte_deletion_process_start`, sites 2 and 3 of §15.3)
    and exactly **1** triggered update is scheduled.
27. A *worse but finite* metric from the current next hop (3 where the entry has 1) is accepted
    immediately: the entry's metric becomes 3 and a triggered update is scheduled.
28. The same metric from the current next hop changes nothing except the route-invalid timer,
    which is rescheduled to `now + 180`: **0** convergence events, **0** triggered updates.

**Split horizon and advertisement modes**

29. S1, default mode (Split Horizon with Poison Reverse), R1's update on interface 1 after
    convergence carries exactly **3** entries, in prefix order 10.0.1.0, 10.0.2.0, 10.0.3.0, with
    metrics **0, 16, 16**. Packet size 512 bits.
30. The same with `Advertisement Mode` = `Split Horizon`: exactly **1** entry (10.0.1.0, metric
    0), packet size 192 bits.
31. The same with `Advertisement Mode` = `No Filtering`: exactly **3** entries with metrics
    **0, 0, 1**.
32. An interface with a primary 10.0.2.1/24 and a secondary 10.0.2.129/25 in the same major
    network, in either split-horizon mode: exactly **1** message per update (the secondary is
    skipped). In `No Filtering` mode: exactly **2**.
33. An interface with a primary 10.0.2.1/24 and a secondary 192.168.9.1/24: exactly **2** messages
    per update in every mode, with destinations 10.0.2.255 and 192.168.9.255 (`Version` 1).

**Versions, destinations and ports**

34. `Version` 1 everywhere: every update goes to the subnet broadcast address of the sourcing
    range (10.0.2.255 for 10.0.2.1/24), with UDP source port 520 and destination port 520, and
    every entry's mask field is 0.0.0.0.
35. `Version` 2 everywhere: every update goes to 224.0.0.9, ports 520/520, and the command ICI
    carries `strm_index` equal to the outgoing interface index.
36. `Send Version` = `Version1&2` with `Send Style` = `Broadcast`: exactly **1** message per
    address range per update, destination the subnet broadcast address, every entry's
    `update_version` = 2.
37. The same with `Send Style` = `Broadcast & Multicast`: exactly **2** messages per address range
    per update, **both** to the subnet broadcast address, of identical bit size; the first carries
    `update_version` 2 with real masks, the second `update_version` 1 with mask 0.0.0.0 and
    `route_tag` 0.
38. `Send Version` = `None`: **0** messages on that interface, while it still receives.
39. `Receive Version` = `Version2` and an incoming packet whose entry 0 has `update_version` 1:
    the RIP table is unchanged, and `RIP.Traffic Received (packets/sec)` still records 1.
    `Receive Version` = `None`: every packet ignored. `Receive Version` = `Version1&2`: both
    accepted.

**Auto-summary and masks**

40. R1 knows 10.1.1.0/24 and advertises out an interface addressed 192.168.5.1/24 with `Version` 2
    and `Auto Summary` enabled: the advertised prefix is **10.0.0.0 mask 255.0.0.0**.
41. The same with `Auto Summary` disabled and the interface `Send Version` = `Version2`:
    **10.1.1.0 mask 255.255.255.0**.
42. The same with `Auto Summary` disabled but `Send Version` = `Version1&2`: still summarised to
    **10.0.0.0 mask 255.0.0.0** — disabling auto-summary is only honoured for pure RIPv2.
43. A RIPv1 entry for 10.1.2.0 received on an interface addressed 10.1.1.1/24 installs mask
    **255.255.255.0**; an entry for 172.16.5.0 on the same interface installs mask
    **255.255.0.0**.
44. Router `Version` 1, RIP table already holding 10.0.0.0/8 with metric 2 learned from gateway
    G, and an update from G for 10.1.2.0: the lookup is a longest-prefix match, so it finds the
    existing 10.0.0.0/8 entry instead of creating a new one, and the table size is **unchanged**
    in every sub-case. With router `Version` 2 the lookup is exact, finds nothing and the table
    grows by **1**.
    **Correction (implementation, 2026-12-10).** The 10.0.0.0/8 entry cannot have been learned as
    a *RIPv1* update on the interface G is reached over, because `rip_smask_select` would have
    stored it under that interface's own mask whenever the two are in the same major network
    (§8.8). For the stored mask and the computed mask to differ at all, the entry has to come from
    a RIPv2-sourced update (whose mask travels on the wire), from another interface in a different
    major network, or from a redistribution. The test is run with G announcing 10.0.0.0 as a
    version-2 entry while the router itself runs `Version` 1, which is the smallest configuration
    that reaches both sub-cases.
    - advertised metric 1 (computed 2, equal to the stored metric): nothing changes except that
      the route-invalid timer is rescheduled to `now + 180`; **0** convergence events, **0**
      triggered updates.
    - advertised metric 3 (computed 4, different, same gateway): `rip_rte_entry_update` runs, and
      because the mask it computes for the *advertised* address (255.255.255.0, from
      `rip_smask_select` on the receiving interface) differs from the entry's stored 255.0.0.0, it
      takes the delete-and-re-add branch: the 10.0.0.0/8 entry disappears and a 10.1.2.0/24 entry
      with metric 4 takes its place. Table size still unchanged, **prefix changed**. Note that the
      IP-side delete on that branch is issued for the *advertised* address with the *old* mask
      (10.1.2.0/8), which matches nothing, so the FIB keeps a stale 10.0.0.0/8 entry owned by RIP
      — our port must delete the entry's own (address, mask); §18.12 does not list this separately
      because fixing 18.12a/d also fixes it.

**Equal-cost and the heuristic**

45. A triangle in which R1 learns 10.0.9.0/24 with metric 2 from two different neighbours: the
    RIP table holds exactly **1** entry for it and the FIB gets exactly **1** next hop from RIP.
46. With the route-invalid timer pending at `t0 + 180`, an equal-metric update from a *different*
    gateway at `t0 + 89.9` leaves the next hop unchanged; at `t0 + 90.1` it replaces the next hop.
    Neither case schedules a triggered update, and in the second case the new next hop appears in
    the next **regular** update.

**Silent, passive and triggered interfaces**

47. `Silent Mode` enabled on R1 interface 1: **0** messages sent on it, while a route advertised
    by R2 still appears in R1's table.
48. `Silent Mode` enabled on *every* interface of R1: **0** messages sent at all, and exactly
    **1** Attribute Settings log entry. Exactly **one** regular-update event is still scheduled
    and still fires — the first one, which `rip_init_rte_table` schedules at the start time
    without consulting `SILENT_PROCESS`; `rip_rte_message_broadcast` then finds no Active
    interface, and `rip_regular_update_schedule` declines to schedule a successor, so the chain
    stops there. Also **0** triggered updates ever, since `rip_triggered_update_schedule` returns
    failure for a silent process.
49. An interface IP reports as unconnected: mode Disabled, **0** messages on it, but its connected
    route is in the RIP table and is advertised on the other interfaces.
50. `Triggered Extension` enabled on R1 interface 1, 600 s run, and R2 interface 0 set to
    `Silent Mode` so that R1 never learns anything and never triggers: exactly **1** message on
    interface 1 (the very first update, sent because `FIRST_UPDATE` is still true) against
    **20** on interface 0. Without the silent neighbour the count on interface 1 is
    1 + (number of triggered updates), which is 2 for a converged S1.
51. Routes learned on a `Triggered Extension` interface have `permanent` = true, get **no**
    route-invalid timer, and produce **0** Timeouts entries even when the neighbour stops sending
    for 600 s. A link failure on that interface clears `permanent`, so the route can then die
    (§13.3).

**Redistribution**

52. A static route 192.168.7.0/24 redistributed with `Default Metric` 5: the RIP entry has metric
    5, next hop invalid, `intf_rcvd` −1 and **no** pending timer; it is advertised on every Active
    interface with metric 5 and is **never** poisoned by split horizon or poison reverse; exactly
    **1** triggered update is scheduled (0 if the redistribution arrives before the start time,
    because `FIRST_UPDATE` is still true); the entry is **not** installed in the FIB by RIP.
53. Withdrawing that redistribution (our fixed behaviour, §18.12c): the entry's metric becomes 16,
    a flush timer is scheduled at `now + 60`, the FIB entry is updated, and the entry disappears at
    exactly `now + 60`. With the fidelity switch `opnet rip redist withdraw` set: **no** flush
    timer and the entry persists for the whole run, advertised with metric 16 in every update.
54. The two directions are **not** symmetric. A RIP-learned route for 192.168.7.0/24 followed by
    a redistribution of the same prefix: the redistributed route wins (§8.4), the old entry's
    route-invalid timer is cancelled, and the entry ends with next hop invalid and no timer.
55. The reverse order — RIP holds 192.168.7.0/24 as a redistributed route and a neighbour
    advertises it — is adopted **only** when the FIB's administrative distance for that prefix is
    ≥ 120 (RIP's own distance) and the stored metric is not below the raw advertised metric
    (§11.4 case B). Otherwise the neighbour's advertisement is discarded with no table change and
    no triggered update.

**Failure and recovery**

56. Node failure with `Failure Impact` = `Retain Route Table`: in the failure event the node has
    **0** pending RIP events (both update timers and every route timer cancelled) and the RIP table
    size is unchanged; every entry's `garbage_collection_started` is false. On recovery every
    entry's change flag is set, a triggered update fires within [1, 5] s, and the next regular
    update is exactly 30 s after the recovery time.
57. Node failure with `Failure Impact` = `Clear Route Table`: the RIP table becomes empty and
    every RIP route leaves the FIB inside the failure event. On recovery only the **primary**
    connected route of each interface returns, so a node with one secondary address has exactly
    **one fewer** connected route after recovery than before.
58. Link failure on R1 interface 1: in the failure event every entry whose `intf_rcvd` is 1 leaves
    the FIB, is poisoned to metric 16 with the change flag set and `permanent` cleared; entries
    with metric ≠ 0 have a flush timer at `now + 60`; the metric-0 connected route 10.0.2.0/24 has
    **no** flush timer and stays at metric 16 until recovery. Exactly **1** triggered update is
    scheduled.
59. Link recovery while the node at the far end is still down: **0** route changes and **0**
    triggered updates. With the far node up: the primary and every secondary range of the
    interface and its subinterfaces is re-added with metric 0, and exactly **1** triggered update
    is scheduled.

**Statistics**

60. S1, `Start Time` `constant (7.0)`, 600 s, no topology change: each router sends 20 updates on
    each of its 2 Active interfaces = **40** messages, so `RIP.Traffic Sent (packets/sec)` holds
    40 unit samples and 40 zero samples, and `RIP.Traffic Received (packets/sec)` on R1 holds
    **20** unit samples (only R2's updates reach it).
    **Correction (implementation, 2026-12-10).** "No topology change" does not mean "no triggered
    update": learning the neighbour's subnet at the start time *is* a route change, so each router
    also sends one triggered update per Active address range once (two messages), and the totals
    are 40 **regular** messages plus those. The test asserts the regular count exactly and the
    sample pairs against the actual message count, which is the only reading that holds for both
    tie-breaks of the two routers' first broadcasts.
61. `RIP.Traffic Sent (bits/sec)` sums to the sum of the 40 packet sizes in bits; the **global**
    statistic has the same total and there is **no** global packets/sec statistic.
62. `UDP.Traffic Sent (Bytes/Sec)` for each of those messages is the `length` field, i.e.
    `12 + 20 n` bytes, and `UDP.Traffic Received (Bytes/Sec)` is the received datagram's bits
    divided by 8 — the two agree for the same message.
63. Convergence activity events on R1 over a converged S1 run: exactly **1** (the addition of
    10.0.3.0/24). The initial load of connected routes contributes **0**, because it happens while
    `FIRST_UPDATE` is true, and R2's poisoned 10.0.2.0 entry contributes **0** because metric 16
    from a gateway that is not the entry's next hop matches none of the response-loop branches.
    The count depends on event order when both routers have the same `Start Time`: R1's own first
    broadcast must run before R2's update arrives, or `FIRST_UPDATE` is still true and the count
    is **0**. Give R2 `constant (7.5)` to make the test independent of the tie-break.

**Simulation efficiency**

64. `RIP Sim Efficiency` enabled, `RIP Stop Time` 100, `Update Interval` 30,
    `Start Time` `constant (7.0)`: regular updates at exactly 7, 37, 67 and 97 — **4** of them —
    and none afterwards; **0** Timeouts entries (both route timers are 1e100); exactly **1**
    Results log entry for the efficiency warning.
65. `RIP Sim Efficiency` enabled with `Update Interval` 200 and `RIP Stop Time` 100: the stop time
    becomes exactly **405** (2 × 200 + 5) and exactly **1** Attribute Settings log entry is
    written.
66. A redistribution event delivered after the stop time writes exactly **1** Results log entry
    and schedules **0** triggered updates.

**Engine properties**

67. Determinism: the same seed gives bit-identical scalar and vector results for 1/2/4 partitions
    and 1/2/4/8 threads. The only draws are one `Start Time` per routing instance and one delay
    per *scheduled* triggered update, in the order of §19.7.
68. The FSM exported as JSON has 12 states with the names and kinds of §3 and the **21**
    transitions of §3.2 in the given order (3 out of `init`, 2 out of `init_rte_table`, 8 out of
    `wait`, one each out of the eight remaining states, and **none** out of
    `import_rte_table`); `rip_udp_v3`'s has 5 states and 7 transitions (§5).
69. Every statistic of §15 is registered at begin-simulation even on a node where RIP is never
    enabled, and registering them twice is refused.

---

## 21. What I could not verify, and why

Everything in this section is a gap in the evidence, not a design choice.

1. **No live run.** Every claim comes from reading the extracted sources, the binary model files
   and one node model. The Windows VM with the real simulator was reachable in principle during
   this work, but no RIP scenario of ours exists inside it yet (`sim/HANDOFF.md`, "Next steps":
   the very first reference capture is still mm1-queue), so not one number here has been compared
   against a run of the real model. In particular the exact update times, the packet sizes on the
   wire and every statistic total in §20 are *derived* from the code, not observed.

2. **The attribute tree's nesting — now resolved, except for one thing.** `Routing Policies` is a
   child of `Route Filters` (which has exactly three children) and `Offset Lists` is its sibling
   under `Process Parameters`; the four interface tables are siblings under `RIP Parameters`.
   §14.1 has been corrected and the caveat withdrawn. What is still **UNVERIFIED** is whether the
   three interface tables other than `Interface Information` carry exactly the same ten columns:
   their scalar columns were read and do match, but each table's two compound columns
   (`Route Filters`, `Offset Lists`) are emitted after the scalar columns of the *next* table in
   the binary, so attributing each compound pair to its own table rests on counting, not on a
   decoded parent link. Nothing reads the extra tables' rows for an IPv4 RIP interface in any
   case, except through IP's name-to-row lookup.

3. **Attribute ranges — partly resolved.** Decoded: `Cost` 0..16, `Update Interval` minimum 0
   with no maximum, `Default Metric` 0..15, the per-protocol `Metric` 0..15, `Administrative
   Weight` minimum 0. Still **UNVERIFIED**: the ranges of `Route Invalid`, `Flush` and `Holddown`
   (default and symbol map decoded, range not), and `Administrative Weight`'s maximum. The code
   checks none of them, so a scenario file can carry a nonsense value past the GUI; our port
   should range-check on load.

4. **`Address Family`, `Status`, `Name`, `Network Information`, `Default Information Originate`,
   `Offset Lists`, `Holddown`, `Route Filter` (the per-protocol one) and IGRP's / IS-IS's
   `Process Tag` are stated to have no effect** on the strength of one argument: no
   `op_ima_obj_attr_get*` call in `rip_v3.pr.c` names them. That is strong for this process but it
   does not prove that no *other* model reads them out of RIP's attribute tree (the IP model walks
   protocol attribute trees for its own purposes). I did not search the whole library for readers
   of RIP's attributes.

5. **`passive_rip` semantics.** I read how RIP obtains it (IP's module state variable) and what
   RIP does with it, and I traced that the missing-row path marks interfaces Active — hence the
   conclusion in §4.8 that a passive-RIP host sends updates. I did **not** read IP's own code to
   learn when `passive_rip` is set, nor confirm the conclusion in a run. If IP sets it only for
   hosts that are meant to listen, this is a model bug; if it is deliberate, it is a feature. Tests
   8 and 9 encode the conclusion, so if a later run contradicts it, those two tests are where to
   look.

6. **`rip_redist_get_best_route` beyond the directly-connected branch.** I read the withdrawal
   case and the whole `UPDATE_DIRECT` case including the backup-list walk, and the remaining
   redistribution types follow the same shape (metric from the redistribution matrix, sentinel
   replacement, route map, `rip_new_rte_entry_is_better`), but I did not read them line by line.
   The metric sentinels are now decoded: `include/ip_rte_support.h` defines
   `IpC_Use_Igp_Metric` = -2, `IpC_Use_Redist_Protocol_Metric` = -3 and `IpC_Invalid_Metric` = -7
   (the same enum also has -4, -5 and -6, which RIP never tests). What remains unread is the body
   of the non-direct redistribution types.

7. **The IP-side functions RIP calls.** `Ip_Cmn_Rte_Table_Entry_Add`, `_Entry_Update`,
   `_Route_Delete`, `_Entry_Exists`, `Ip_Cmn_Rte_Table_Install_Routing_Proc`,
   `ip_cmn_rte_table_proto_init`, `ip_rte_support_prefix_distance_obtain`,
   `Ip_Address_Multicast_Register`, `ip_rte_addr_local_network`,
   `ip_rte_intf_tbl_index_from_port_info_get` and the ACL/route-map entry points are used here as
   black boxes with the semantics `sim/docs/spec-ip-icmp.md` already gives for our FIB. I did not
   re-read IP's implementations for this document, so where RIP's behaviour depends on a detail of
   theirs (for example exactly when `Ip_Cmn_Rte_Table_Entry_Update` promotes a backup route) the
   claim is only as good as that spec.

8. **The `header` field's default.** The 24-bit `header` field is marked "set" in the format file
   while the other two are "unset", so it has a default value, but I could not isolate which
   bytes of the record hold it. Since no code reads or writes the field, the value cannot affect
   anything except a packet dump.

9. **Node-model coverage.** I inspected exactly **one** router node model
   (`atm4_ethernet2_gtwy_adv.nd.m`). The claims that the RIP module is named `rip`, that the UDP
   module is named `udp` and runs `rip_udp_v3`, and that the four local statistics plus the two
   convergence statistics are promoted, are verified for that model only. I inferred the module
   names from the stream names (`rip_to_udp`, `udp_to_rip`) rather than reading the module-name
   records directly, because the string table de-duplicates short names.

10. **Which node models run RIP at all, and their defaults.** A binary `grep` for `rip_udp_v3`
    across the 384 extracted node models did not match (the name is stored in a form plain `grep`
    does not see), so I cannot say how many node models carry RIP or whether any of them override
    the process-model defaults of §14 at the node level. Node-level overrides are the usual way
    OPNET ships different defaults, so §14's numbers are the *process model's* defaults, which a
    node model may replace.

11. **`rip_support.ex.c` is from a different revision** than `ip_with_rip_v3.h`: its free
    procedure names two route-entry members the header does not declare. So that one file cannot
    be the exact source of the shipped binary, and the two functions in it that I quote
    (`Rip_Rte_Table_Lookup`, `Rip_Support_Cmn_Rte_Table_Entry_Add`) might differ in the revision
    that was actually built. The route-map match and alter functions are in the same file and
    carry the same caveat.

12. **`RIPC_RTE_TIMEOUT` is the only self-interrupt code besides the two update codes — now
    verified, not just likely.** `rip_v3.pr.c` contains exactly **one** `op_intrpt_schedule_self`
    call, inside `rip_event_schedule`, which is declared `static` and therefore unreachable from
    any package file; its four call sites pass only `RIPC_REGULAR_ROUTE_UPDATE`,
    `RIPC_TRIGGERED_UPDATE` and `RIPC_RTE_TIMEOUT`. The one other scheduling call in the file is
    `op_intrpt_schedule_call` for the small-flush-timer log, which delivers a call interrupt to a
    function and never reaches the FSM. So no fourth code can arrive, and the residual risk
    §3.1 warns about is a model-maintenance hazard rather than a live one. **VERIFIED** `[v3.c]`.

13. **ODB trace output.** The eight trace tags of §16.3 are verified; what each trace *prints* is
    not, because the print helpers (`rip_rte_route_table_print`, `rip_rte_pkt_print`,
    `rip_rte_update_set_print`, `rip_rte_table_entry_print`) were deliberately skipped — they
    produce no simulation behaviour and reproducing their text would be the one thing the
    clean-room rule most clearly forbids.

14. **Log message bodies.** §16.2 gives, in our own words, what each message is *about*, taken
    from the first line or two of each body. The full text of each message (symptom, cause,
    remedy, which is three to fifteen lines in the real model) is deliberately not reproduced and
    not paraphrased further. Our port must write its own messages under the same handles,
    categories and limits.

15. **RIPng.** §17 is a shape sketch from the FSM block and the header only. The seven action
    functions were not read, no RIPng attribute was decoded, and the RIPng packet format's field
    sizes were not confirmed (only that it has the same three-field shape). Nothing in §17 should
    be relied on when the IPv6 wave starts; re-derive it then.

16. **The `inet_encap_req` ICI.** I read which fields `rip_udp_v3` writes, but not the format
    file, so the field list in §7.3 is "what UDP sets", not "what the ICI has".

17. **Whether the shipped `RIP Sim Efficiency` default is also the default a scenario sees.** The
    default I decoded (Enabled, with `RIP Stop Time` 65.0) is the one `rip_v3.pr.m` declares. A
    simulation attribute's effective default can in principle be overridden by a scenario's
    attribute file or by a global preference, and §14.4's consequences all follow from the
    declared value, which no live run has confirmed. This is the single claim in this document
    whose being wrong would change the most numbers, so it is the first thing to check once a
    reference scenario exists.

18. **Secondary-address ordering.** §10.1 walks secondary address ranges by ascending index and
    §13.4 walks them starting at index −1 for the primary. Both are read from the loops. Whether
    IP returns them in configuration order is IP's business and is not verified here, but the
    advertised message order depends on it.

---

## 22. Corrections and notes from the implementation (2026-12-10)

`sim/modules/rip` implements this document. Everything below is something the implementation
found that the specification had wrong, left open, or could not have known; the two inline
corrections above (acceptance 44 and 60) belong to the same list.

**22.1 The per-entry version needs a carrier of its own.** §6.1 and §6.2 are right that the
version is not on the wire — the 24-bit `header` field is never written and the receiver reads
entry 0's `update_version` out of the C structure. An implementation whose packets have no hidden
C structure therefore has nowhere to put it. Our `rip_message2` has a fourth field,
`update version`, declared with a width of **0 bits**: it carries the resolved version, adds
nothing to the packet's size, and leaves the sizes of §6.1 exactly as they are (32 + 160n bits).
The entry blob itself is the byte-exact RFC 2453 layout §6.2 derives (AFI 2, route tag, address,
mask, next hop, metric), so a message is also decodable, which the reference's is not.

**22.2 A redistributed entry's route tag is 0 on a RIPv1 router.** §12.2 shows `ExtRoute` passing
`RIPC_VAL_TAG` to `rip_rte_new_entry_add`, and §8.6 says that argument is **ignored** and the tag
is derived from `update_version`. Since `ExtRoute` passes `VERSION` as the update version, a
redistributed route on a router whose `Version` is 1 is stored with tag 0, not 1. §8.6 wins; the
`RIPC_VAL_TAG` in §12.2's pseudocode is dead.

**22.3 Acceptance 8 is only reachable if IP wakes the process.** A node that is neither a gateway
nor a passive-RIP host never gets the "operate" notification from `sim/modules/ip` at all
(`ip.md`: the wake-up loop returns early), so `rip_v3` stays in `init` and never reaches the
`idle` state the test is about. The test injects the notification itself, which is what the
reference's IP evidently does. Whether the real `ip_dispatch` wakes RIP on such a node is the one
thing that would have to be observed in the reference to close §21.5.

**22.4 Acceptance 32 and 33 cannot be driven through our IP.** Both need a secondary address
range, and `ip::IfaceConfig` has no column for one. The per-range loop and the
"skip a secondary range in the same major network" rule of §10.1 are implemented, and the primary
range exercises the loop, but the skip condition has no test that could fail. Recorded as a gap
in `sim/docs/rip.md`.

**22.5 RIPv2 cannot be delivered yet.** §19.6 expects `Ip_Address_Multicast_Register` and records
multicast as a known gap of `ip.md`. It is worse than "the group is not registered": our IP
*refuses* a multicast datagram from above, so a `Version 2` update is dropped inside the sending
node. The send side (destination 224.0.0.9, the outgoing interface index in the command ICI, the
version-2 entries) is reproduced and tested; delivery waits for IP's multicast wave. A RIPv2
scenario that has to converge must use `Version1&2` with `Send Style` `Broadcast`, which §10.2
shows carries version-2 entries to the subnet broadcast address.

**22.6 The transport and IP disagreed about the request ICI.** §19.4 says RIP needs the
`udp_command_v3` ICI and the multicast branch of §5.4 from the udp module, and §7.3 lists the
fields `rip_udp_v3` fills in the *inet* form of the encapsulation request. Our `rip_udp_v3` does
fill that form, whose addresses are canonical text — and `ip_encap_v4` read `dest_addr` and
`src_addr` as int32 only, so every RIP datagram reached IP with the destination 0.0.0.0 and was
dropped as "No route to destination". Fixed in `sim/modules/ip` (`ip_encap` now accepts either
form); without it no RIP message can leave a node.

**22.7 `update_stop_time` cannot be shared.** §2.9 notes that the reference keeps it in a
file-scope static shared by every RIP process of the simulation, and asks for it to live on the
`Network` instead. Sharing it is not only a container question: the value is *mutated* at
initialisation by any node whose `Update Interval` is at or above the stop time (§4.7), so a
shared value makes one node's update times depend on another node's attributes and on the order
the nodes initialised in — a cross-partition write and a result that depends on the partitioning.
Our port keeps it per node and records the divergence. The small-flush-timer log entry of §16.2,
which really is once per simulation, lives in a per-network record — see §22.7a for what that
record got wrong at first.

**22.7a Correction to 22.7 (2026-12-10).** The last sentence of 22.7 was wrong on two counts, and
the review that found it is right. The per-network record *was* mutated outside the lock —
`globals_of` returned it by reference and the caller then did the read, the `push_back`, the
`std::sort` and the increment unlocked, which `init_rte_table` runs inside the parallel event
loop, so it was a real data race (ThreadSanitizer reports it) and the entry could be written
twice. And the entry's text does **not** "name no node": `op_prg_log_entry_write` prefixes the
writing module's hname, so the line reads `R1.rip [Protocol/RIP/Timeouts] ...` and said which node
won the race. Both are fixed as §18.12p describes: the record is only ever mutated through locked
helpers, `globals_of` returns a copy, and the single entry is written at end-of-simulation by the
lowest-numbered offender with the whole sorted offender list in its body. The determinism gate
now digests `Network::logs()` and the global statistics as well, so an entry written straight
through `op_prg_log_entry_write` cannot slip past it again.

**22.8 `op_ev_state` is not needed after all.** §19.6 lists it as blocking, because
`rip_event_delete` frees a cancelled event's heap state through it. An implementation that owns
the event-state records itself — a slab addressed by index, with the index kept beside the timer
handle in the route entry — releases the record on the cancel path directly and never asks the
engine for it. That is also the deterministic choice: the record names the route by prefix rather
than by pointer. §19.6's "blocking" entry can be withdrawn.

**22.9 A process whose `init` state is unforced swallows its first scheduled interrupt.** Not a
statement about RIP — `rip_v3`'s `init` is unforced by design, and the interrupt it waits for is
IP's notification, which is exactly what the transition out of `init` consumes. It matters for
anything written *beside* RIP: a model that schedules its own first event from an unforced `init`
never sees it, because the FSM leaves `init` on that very interrupt. Both test stubs
(`rip_test_peer`, `rip_test_injector`) therefore have forced `init` states.

**22.10 Module creation order is part of the node model.** A module's events at one simulation
instant are ordered by its objid (`sim/docs/kernel.md`: the key is (time, priority, source, seq)),
so a node whose `ip` module is created before its `udp` module runs IP's wake-up phases — and
therefore RIP's CREATE_PORT command — before UDP's own initialisation. The port binding then
fails. In the reference the same ordering question is answered by the node model's own object
ids; our node builders create `rip`, `udp`, `ip_encap`, `ip` in that order.

**22.11 The convergence package is still missing.** §19.6 asks for a shared convergence helper
(OSPF registers the same four statistic names). This module registers the four names itself,
counts activity events at the four sites of §15.3, and writes the **local** duration once, at the
end of the simulation, over the window its own activity spanned. The global
`RIP.Network Convergence Duration (sec)` is the whole network's window and is left unwritten until
the helper exists — filling it from each node would make it N unrelated samples (§18.14.5). When
the helper arrives, the writes move into it; the four sites do not change.

**22.12 Acceptance 26's convergence count was 1 and should be 2.** The path it describes — metric
16 from the current next hop for a known route — runs `rip_rte_entry_update` (site 2 of §15.3)
and then `rip_rte_deletion_process_start` (site 3), and both trigger an activity event, in the
reference as much as in this port. The number in the test is now 2, with the two sites named; this
is the same kind of correction acceptance 44 and 60 already carry inline.

**22.13 Acceptance 7's change-flag clause is vacuous, and the guard it is about is unreachable.**
§20's acceptance 7 asks that "no route entry has its change flag set" in the imported-table state.
A process that takes the `IMPORT_TABLE` arc never runs `rip_init_rte_table`, so its table is
empty and the clause holds trivially. The guard the clause is really about —
`if (routing_table_import_export_flag != IP_RTE_TABLE_IMPORT)` inside `rip_rte_new_entry_add`
(§8.6) — cannot be reached from the two transition conditions of §3.1 either, in the reference or
here: `IP_NOTIFICATION` requires the flag *not* to be Import, and `IMPORT_TABLE` leads to a
terminal state. It is the reference's own defensive code. The suite keeps acceptance 7 as the
terminal-state test (and now pins the **one** missing-transition error the state produces, which
the old loop-over-errors form could not fail on) and exercises the guard in a second case, by
setting the flag after initialisation and making a `Clear Route Table` recovery reload the
connected routes, with the flag-unset run as the control.

**22.14 The attribute ranges of §14.3 and §14.2 admit two values that are not usable.** `Cost` 0
makes a learned route metric 0 — a pseudo-connected route (§18.12o) — and `Update Interval` 0
livelocks the run (§18.12q). Both are inside the ranges the attribute descriptions give, so both
are validated by this port rather than trusted: the metric of a learned route is floored at 1, and
a non-positive update interval is replaced by 30.0 with a log entry. §21's open question 3
("attribute ranges — partly resolved") can be closed for these two.
