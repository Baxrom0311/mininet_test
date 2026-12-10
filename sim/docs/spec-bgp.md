# spec-bgp — OPNET Modeler 14.5 BGP-4 (`bgp` / `bgp_conn`)

Behaviour specification for a from-scratch NetLab `bgp` module, written from a study of the real
OPNET 14.5 standard model library on this machine (`~/opnet_std/std/bgp/`,
`~/opnet_std/std/include/bgp*.h`). Everything below is a paraphrase in our own words; no OPNET
text, code, comment or model file is reproduced. Identifier names (states, events, attributes,
statistics, packet fields, constants) are kept verbatim, because our implementation must expose the
same names — that is a fact about the interface we have to reproduce, not copied prose.

The reader is an engineer who will implement BGP-4 in C++23 on the NetLab process/FSM engine
(`sim/docs/process.md`) without ever looking at OPNET.

Clean-room check, re-run after the independent fact-check below: a 7-gram word-level comparison of
the whole document against every file under `~/opnet_std/std/bgp/` and
`~/opnet_std/std/include/bgp*.h`. **230 of the document's 40 267 7-grams occur in the sources**, and
every one of them is a run of identifiers or labels that our implementation has to reproduce
1:1 — `op_*` and `bgp_support_*` procedure names, `BGPC_*` / `BgpC_*` constant and enum names,
packet-format field metadata (`information`, `integer`, `signed, big endian` and the bit widths),
state, connection-type and AS-path-segment-type name lists, statistic names, log-writer names, and
attribute and symbol-map labels. Five passages that still echoed OPNET comment prose after the
original draft were reworded during the fact-check until no prose overlap remained; the earlier
figure of "36 of 31 976" in this header was not reproducible and has been replaced with the
measured one. No OPNET text, code, comment, documentation sentence or model file is reproduced here
or anywhere in this repository.

## Fact-check record

This document was written by one agent and then **independently fact-checked, claim by claim,
against the same primary sources** by a second agent that did not trust the first. The corrections
that pass made are listed below, so a reader knows which statements were re-derived from the
sources and which were merely re-read. Every correction is marked in place in the section it
affects.

| § | what was wrong | now |
|---|---|---|
| 4.1, 20 test 18 | the `JITTER` multiplier's interval was given with the open end at the wrong side | `(0.75, 1.0]`, keepalive interval `(45.0, 60.0]` |
| 6.4 | the local-address resolution was described from the function's stale comment (walk the interfaces, prefer a loopback) | the function takes TCP's chosen local address; the interface lookup is only a validity check; there is no loopback rule |
| 9.4 | the own-interface filter was described as covering any host route | it tests `mask length == 32`, so it never fires for an IPv6 /128 although its comment claims it does — a sixth comment-versus-code defect; and at a PE the routing instances must match |
| 10.4 | the advertiser-type heuristic's reachability was left as an inference | resolved: the comment and the code agree for every path the model can build, and the AS_SET misclassification is **unreachable**, with the argument spelled out |
| 13.3 | "the function always replaces the caller's route with the copy" | true on every exit *after* the copy is made; the well-known-community rejections return before it exists |
| 13.8, 20 test 53 | a route suppressed by NO_EXPORT / NO_ADVERTISE was said **not** to count as a policy discard | it does count: the caller writes the statistic on any `OPC_FALSE` and cannot tell the two cases apart |
| 14.2.1 | a process selector was claimed for IS-IS and IGRP | only OSPF (`Process Tag`, a string) and EIGRP (`AS Number`) have one |
| 14.2.2 | `BGPC_REDIST_METRIC_NOT_CONFIGURED` was presented as a macro | it is a local variable inside `bgp_redist_set` |
| 15.1 | `Failure Detection Mode` was left UNVERIFIED | default **Fast External Fallover**, so fallover is on by default; the attribute is router-wide |
| 15.1 | `Status` was described as if the process model read it | the model never reads it; `disabled` comes only from the router-ID / interface test |
| 15.1 | the `Keep Alive Timer` description was paraphrased too charitably | the description asserts the attribute has no simulation effect, which is false |
| 15.1.1 | the router-wide table omitted the whole flow-analysis-only attribute group | added, with decoded defaults |
| 15.2 | the two administrative-weight symbol maps were said to be identical | they are not; the iBGP map adds 200 and both add 220 |
| 15.3 | `Update Source` default | `Not Used`, not `Default` |
| 15.3 | `Allow Own AS Number` was described as a count of permitted occurrences | it is a three-value toggle, default `Disabled` |
| 15.3, 15.4, 15.4.1 | two different per-neighbour timer trees were merged into one | split, with both sets of defaults and symbol maps; the invented MRAI maximum of 600 removed |
| 16.3, 9.8, 20 test 72 | three convergence trigger sites | four — the periodic scan is the fourth |
| 20 tests 9, 10 | the row-17 MED-guard defect was attributed to the iBGP case | it shows up in the **eBGP** case (384 vs 440 bits); the iBGP case is 496 either way |
| 20 test 60 | the redistribution-source count was given as `IPC_DYN_RTE_NUM − 1` | at most 9; everything outside the switch falls through `default` |
| 10.3 | the "MED only within one AS" guard was described without its confederation consequence | every confederation-internal route reports first AS = 0, so MEDs **are** compared across member ASes |
| 20 tests 37, 38 | a confederation prepend was said to produce one AS-path segment | it produces two: the empty leading `As_Sequence` is never removed, and that is what decision step 7 counts |
| 19.5 | "98 distinct `op_*` procedures"; `op_prg_cmo_*` | 81; the calls are `prg_cmo_define` / `prg_cmo_alloc`, with no `op_` prefix and no cmo dealloc |
| header | the clean-room n-gram figures | re-measured |

Additions the fact-check made rather than corrections: §3 (`Create_Connection` enables the failure
and recovery interrupts last), §4.4 (the withdrawal list is NIL when empty and is built in reverse
Adj-RIB-In order), §12.4 (the scan's FIB-change early-out), §12.5 (`bgp_fast_fail_notify` invokes
one child inside the current interrupt rather than scheduling a new one).

### Corrections the implementation pass made

A third agent then implemented the module (`sim/modules/bgp`, see `sim/docs/bgp.md`) and corrected
nine more claims. Each one was re-derived from the same primary sources before the text was
changed, and each is marked in place in the section it affects.

| § | what was wrong | now |
|---|---|---|
| 3.2 | `Active`'s executives were not described, and the `BGP_CHILD_IND` row's empty action read as "nothing happens" | §3.2.1 added: `Active`'s **exit** executives are where the speaker processes the withdrawal list a child parked, with the interrupt code as the calling peer id. Without them a hold-timer teardown never withdraws its routes |
| 3.7 | the IDLE+`Cease` reaping rule was read as "i.e. closed by collision resolution" | the catch-all teardown branch of §4.4 records `Cease` too, so an AS mismatch or a peer reset also reaps the child; an AS mismatch is terminal |
| 4.4, 7.5.1, 18.3 row 20 | `MAX_RETRY_COUNT_REACHED` was presented as a live branch of `IDLE`'s enter executives, and the session was said to stay in `IDLE` after the cap | the counter is zeroed by the first statement of the body, so that branch is **unreachable**: the give-up records `Tcp_Abort`, never `Max_Retries`, and arms the Restart timer, so the cycle repeats |
| 7.3 | the OPEN's `My Autonomous System` and `BGP Identifier` were listed as signed integers with no note | both carry unsigned quantities their signed slots cannot hold; the note and the port's choice are recorded in §7.3 |
| 20 test 19 | the four opens were spaced by the ConnectRetry period alone | plus the transport's own give-up time, and the recorded error code is `Tcp_Abort` |
| 20 test 24 | one NOTIFICATION with error code 8 on a collision | **two**, one per end: both nodes resolve their own duplicate pair and both close the same connection |
| 12.4 | the scan's neighbour revival was given as "state Idle and reachable" | plus two more guards -- **only from the initiating side** and **not while the node is in `Node failure`** -- and the metric part runs first and propagates with peer id -2 |
| 4.15 | a NOTIFICATION received in `ESTABLISHED` was said to be destroyed later, in `IDLE`'s exit executives | the stream branch's `op_pk_destroy` is unconditional, so it is freed in `ESTABLISHED`'s exit executives like every other message |
| 9.11, 9.12 | `bgp_new_routes_propagate` was described in one line as walking "every other connection", and `bgp_support_unreachable_routes_list_prune` and `bgp_support_mrai_delayed_rtes_purge` were missing or one-line | §9.12 now carries the function in full: every established connection is visited and the source-peer skip is **per route**, which is what lets a replacement route reach the peer whose own route went away; and each peer's withdrawal list is pruned to the prefixes its own Adj-RIB-Out holds **from the withdrawing peer**, with each survivor's MRAI deadline reset (§9.11). The purge that runs before it also CREATES an MRAI entry for a withdrawn prefix the peer never had, which delays that prefix's first later advertisement (§5.5a) |

Everything else in this document was re-checked against the sources and found correct, including
both FSM tables and their condition order, the four timers, all four packet formats and their
arithmetic, the UPDATE size formula and its two defects, the nine-rule decision process and its
`||` defect, the export pipeline, the loop checks, the policy precedence chains, the statistics and
their registration/rename pattern, the log handles and the results-limit defect, and the remaining
acceptance-test arithmetic.

## Source tags

Every claim below carries a tag naming the file it came from, and is marked **VERIFIED** (I read it
in that file and say what I saw) or **UNVERIFIED** (inference, RFC knowledge, or something the files
do not show). Unmarked rows of a table inherit the marking stated for the table.

| tag | file (under `~/opnet_std/std/`) | how read |
|---|---|---|
| `[bgp.h]` | `include/bgp.h` (922 lines) | read in full |
| `[defs.h]` | `include/bgp_support_defs.h` (211 lines) | read in full |
| `[log.h]` | `include/bgp_notif_log_support.h` (89 lines) | read in full |
| `[ot.h]` | `include/bgp_ot_support.h` (36 lines) | read in full |
| `[bgp.c]` | `bgp/bgp.pr.c` (315 413 bytes) — root process, generated C | header block + FSM block read in full; function block read selectively as cited |
| `[conn.c]` | `bgp/bgp_conn.pr.c` (164 228 bytes) — per-peer child, generated C | header block + FSM block read in full; function block read selectively as cited |
| `[sup.c]` | `bgp/bgp_support.ex.c` (276 235 bytes) | read as cited |
| `[log.c]` | `bgp/bgp_notif_log_support.ex.c` (60 568 bytes) | read as cited |
| `[otc]` | `bgp/bgp_ot_support.ex.c` (24 828 bytes) | read as cited |
| `[pk]` | `bgp/bgp_open_packet.pk.m`, `bgp_update_packet.pk.m`, `bgp_keepalive_packet.pk.m`, `bgp_notification_packet.pk.m` | binary; decoded with `strings -n 1 -t d` and the field-record layout confirmed against `xxd` |
| `[attr]` | `bgp/bgp.pr.m`, `bgp/bgp_conn.pr.m` (binary) | attribute interface decoded with `strings -t d` + `xxd` |
| `inferred` | not in the files | marked UNVERIFIED everywhere it appears |

Three things shape the whole port and are worth stating up front.

1. **The process model names are `bgp` and `bgp_conn`, not `bgp4`.** There are exactly two process
   models: `bgp` (the speaker / manager, one per node) and `bgp_conn` (one dynamic child per
   configured peer). **VERIFIED** — directory listing of `~/opnet_std/std/bgp/` contains exactly
   `bgp.pr.m`/`bgp.pr.c` and `bgp_conn.pr.m`/`bgp_conn.pr.c` and no other `.pr.m`.
2. **BGP has no ICI formats of its own.** `find ~/opnet_std/std -iname 'bgp*.ic.m'` returns nothing.
   Parent↔child parameter passing is done through two plain C structures handed over on process
   invocation: `BgpT_Conn_Info` (the whole shared per-peer record) and `BgpT_Intrpt_Info` (message
   type + packet pointer). **VERIFIED** `[bgp.h]`, directory listing.
3. **One UPDATE carries at most one NLRI prefix.** The UPDATE packet format says so in its own field
   description, and the send path builds one packet per prefix. This is the single most important
   deliberate simplification versus RFC 4271 and it changes the message counts an implementation
   must produce. **VERIFIED** `[pk]` (`NLR Information` field description), `[conn.c]`.

Table of contents

1. Model hierarchy: what runs where
2. Constants, enumerations and architectural values
3. `bgp` — root/speaker process state table
4. `bgp_conn` — per-peer connection FSM
5. Timers
6. TCP transport: how the peer session is opened
7. Packet formats, field by field
8. Path attributes
9. Routing tables (Adj-RIB-In / Loc-RIB / Adj-RIB-Out) and route entries
10. The best-path decision process, in OPNET's exact order
11. iBGP vs eBGP, next-hop-self, route reflection, confederations, peer groups
12. Loop prevention, synchronisation, aggregation
13. Policy: route maps, prefix lists, AS-path filters, community lists
14. Redistribution and network statements
15. Attributes: exact names and defaults
16. Statistics
17. Log messages
18. Deliberate simplifications versus RFC 4271
19. How this plugs into the existing NetLab modules; missing `op_*` KPs
20. Acceptance tests
21. What I could not verify, and why

---

## 1. Model hierarchy: what runs where

OPNET models BGP as a **two-level process tree** inside one processor module (named `bgp` in the
standard router node models). **VERIFIED** `[bgp.c] [conn.c]`.

| level | process model | multiplicity | what it owns |
|---|---|---|---|
| 0 | `bgp` | exactly one per node (root process of the `bgp` module) | the `BgpT_Local_System_Info` record (local AS number, confederation identity, BGP identifier, community lists, route-reflector config, the IP route-module handle and the IP common route table pointer), the Loc-RIB (`BgpT_Rte_Table`), the list of connections, the global and local statistics, all attribute parsing, redistribution, the decision process, and the demultiplexing of received TCP data to the right child |
| 1 | `bgp_conn` | one dynamic child per row of the neighbour configuration | one `BgpT_Conn_Info`: the per-peer FSM, the three timers, the TCP connection handle, Adj-RIB-In and Adj-RIB-Out for that peer, the per-address-family policy and MRAI state |

**VERIFIED** `[bgp.h]` for the structures: `BgpT_Local_System_Info` holds `as_number`,
`confed_id`, `confed_peer_lptr`, `rr_info_ptr`, `my_bgp_identifier`, `bgp_local_stats`,
`community_lists_ptr`, `iprmd_ptr`, `cmn_rte_table_ptr`, `external_as_node`, `conn_lptr`;
`BgpT_Conn_Info` holds `bgp_connection_prohandle` (the child's process handle),
`tcp_connection_id`, `adj_rib_in_ptr`, `adj_local_rib_ptr`, `adj_rib_out_ptr` and the three timer
values.

Note what is **not** a process: there is no per-route, per-prefix or per-address-family process. An
address family is a `BgpT_Conn_Addr_Family_Info` slot inside the connection record, indexed by
`BgpT_Addr_Family`. **VERIFIED** `[bgp.h]` (`af_info_array [BgpC_Addr_Family_Count]`).

### 1.1 The parent↔child shared record

`BgpT_Conn_Info` is allocated by the parent and the pointer is handed to the child; both sides read
and write it. That means in our port the per-peer FSM object and the speaker object must share one
mutable record, not exchange copies. **VERIFIED** `[bgp.h]`, and `[conn.c]` state variable
`conn_info_ptr` (the child keeps a pointer, not a copy).

`BgpT_Conn_Info` fields, **VERIFIED** `[bgp.h]`:

| field | type | meaning |
|---|---|---|
| `neighbor_ip_address` | `InetT_Address` | the peer's address, as configured |
| `neighbor_as_number` | `int` | peer AS; `BGPC_AS_NUM_UNASSIGNED` = −2 means "learn it from the OPEN" |
| `neighbor_bgp_id` | `IpT_Address` | learned from the peer's OPEN |
| `bgp_connection_type` | `BgpT_Conn_Type` | None / Ibgp / Ebgp / Confed_Ebgp |
| `af_info_array[3]` | `BgpT_Conn_Addr_Family_Info*` | per-AF policy, flags, MRAI, weight; `OPC_NIL` when that AF is not enabled on the peer |
| `update_source_addr` | `InetT_Address` | the local address to source the session and the NEXT_HOP from ("update source") |
| `local_info_ptr` | `BgpT_Local_System_Info*` | back-pointer to the speaker's record |
| `tcp_intf_handle` | `ApiT_Tcp_App_Handle` | the handle passed to every TCP API call |
| `hold_timer_value` | `double` | seconds |
| `keepalive_timer_sec` | `double` | seconds |
| `connect_retry_timer_value` | `double` | seconds |
| `adj_rib_in_ptr`, `adj_local_rib_ptr`, `adj_rib_out_ptr` | `BgpT_Rte_Table*` | the per-peer in/out tables; `adj_local_rib_ptr` points at the speaker's Loc-RIB |
| `route_file_name` | `char*` | only for "external AS" stub nodes (see §14.3) |
| `num_updates_sent` | `int` | per-connection counter |
| `unreachable_rte_exists` / `unreachable_rte_list_ptr` | `Boolean` / `List*` | withdrawal hand-off area between parent and child |
| `peer_id` | `int` | locally significant peer index, from `BGPC_INITIAL_PEER_ID` = 0 upward |
| `bgp_connection_state` | `BgpT_Connection_State` | the child's FSM state, mirrored for the parent to read |
| `error_code` | `BgpT_Error_Code` | reason for the last teardown |
| `bgp_connection_prohandle` | `Prohandle` | the child process |
| `tcp_connection_id` | `int` | TCP's connection identifier |
| `flags` | `OpT_uInt32` | `BGPC_CONN_FLAG_ALLOW_AS_IN` (bit 1), `BGPC_CONN_FLAG_AS_OVERRIDE` (bit 2) |
| `locally_initiated` | `Boolean` | true when this node did the active open |
| `fast_external_fallover` | `Boolean` | per-peer enable of the link-failure shortcut |
| `neighbor_site_vrf_name` | `char*` | BGP/MPLS-VPN CE peering only |

`BgpT_Intrpt_Info` is the second hand-off structure: `msg_type` (`BgpT_Packet_Type`) and
`msg_pkptr` (`Packet*`). **VERIFIED** `[bgp.h]`.

---

## 2. Constants, enumerations and architectural values

All **VERIFIED** `[bgp.h]` unless noted.

### 2.1 Interrupt codes (the event vocabulary)

| name | value | raised by |
|---|---|---|
| `BGPC_TCP_ABORT` | 0 | TCP abort indication |
| `BGPC_PROCESS_START` | −11 | self interrupt that starts the speaker |
| `BGPC_CONNECT_RETRY_TIMER_EXPIRY` | −12 | self |
| `BGPC_KEEP_ALIVE_TIMER_EXPIRY` | −13 | self |
| `BGPC_HOLD_TIMER_EXPIRY` | −14 | self |
| `BGPC_DUPLICATE_CONN_CLOSE` | −15 | parent → child (collision resolution) |
| `BGPC_RECOVERY_WAIT_EXPIRY` | −16 | self (after node recovery) |
| `BGPC_RESTART_TIMER_EXPIRY` | −17 | self (IDLE → CONNECT retry) |
| `BGPC_SCAN_NEIGHBOR_DOWN` | −18 | periodic scan procedure invocation |

### 2.2 Sentinels and defaults

| name | value | meaning |
|---|---|---|
| `BGPC_AS_NUM_AUTO_ASSGN` | −1 | AS number to be auto-assigned |
| `BGPC_AS_NUM_UNASSIGNED` | −2 | peer AS not configured (`[bgp.c]`) |
| `BGPC_DEFAULT_AS_NUMBER` | 0 | |
| `BGPC_INVALID_CONFED_ID` | −1 | not in a confederation |
| `BGPC_NO_EBGP_MULTIHOP` | −1 | multihop disabled |
| `BGPC_DEFAULT_EBGP_MULTIHOP` | −2 | "default" symbol for the multihop field |
| `BGPC_DEFAULT_LOCAL_PREF` | 100 | |
| `BGPC_LOCAL_PREF_UNSET` | −1 | |
| `BGPC_DEFAULT_MULTI_EXIT_DISC` | 0 | |
| `BGPC_MULTI_EXIT_DISC_UNSET` | −1 | |
| `BGPC_DEFAULT_DEGREE_OF_PREF` | 100 | |
| `BGPC_IGP_LOCAL_PREF` | 100 | LOCAL_PREF given to routes injected from an IGP |
| `BGPC_DEFAULT_LOCAL_RTE_WEIGHT` | 32768 | weight of locally originated routes |
| `BGPC_INITIAL_HOLD_TIMER_VALUE` | 240.0 s | hold time in force before the OPEN exchange settles it |
| `MAX_CONNECT_RETRY_COUNT` | 3 | |
| `RESTART_TIMER_VALUE` | 60 s | `[conn.c]`, IDLE dwell before retrying |
| `BGPC_MRAI_TIMER_FOR_IBGP` | 30 s | hard-wired iBGP MRAI |
| `BGPC_MRAI_TIMER_JITTER` | 0.001 | |
| `BGPC_NEXT_HOP_SELF_DEFAULT` / `_ENABLED` / `_DISABLED` | 0 / 1 / 2 | |
| `BGPC_FAST_EXTERNAL_FALLOVER` | 0 | symbol-map value |
| `BGPC_NETWORK_REACHABILITY_PEER_ID` | −1 | pseudo-peer for `network`-statement routes |
| `BGPC_REDIST_ROUTE_PEER_ID` | −2 | pseudo-peer for redistributed routes |
| `BGPC_INITIAL_PEER_ID` | 0 | first real peer id |

### 2.3 Well-known communities

| name | value |
|---|---|
| `BGPC_COMMUNITY_INTERNET` | 0 |
| `BGPC_COMMUNITY_NO_EXPORT` | 0xFFFFFF01 |
| `BGPC_COMMUNITY_NO_ADVERTISE` | 0xFFFFFF02 |
| `BGPC_COMMUNITY_NO_EXPORT_SUBCONFED` | 0xFFFFFF03 |

Communities are stored in a 64-bit type `BgpT_Community_Number`; an ordinary (32-bit) community is
distinguished from an extended (64-bit) community by setting the top two octets to 0xFFFF.
**VERIFIED** `[bgp.h]`.

### 2.4 Address families and AFI/SAFI

| name | value |
|---|---|
| `BGPC_AFI_IPV4` | 1 |
| `BGPC_AFI_IPV6` | 2 |
| `BGPC_SAFI_UNICAST` | 1 |
| `BGPC_SAFI_VPNV4` | 128 |

Internal family index `BgpT_Addr_Family`: `BgpC_Ipv4_Address` = 0, `BgpC_Vpnv4_Address` = 1,
`BgpC_Ipv6_Address` = 2, `BgpC_Addr_Family_Count` = 3. Note this is *not* the IANA AFI; it is an
array index. **VERIFIED** `[bgp.h]`.

### 2.5 Enumerations

All **VERIFIED** `[bgp.h]`; values are the C enum ordinals.

- `BgpT_Connection_State`: `Idle`=0, `Connect`=1, `Active`=2, `OpenSent`=3, `OpenConfirm`=4,
  `Established`=5. The printable names used in traces and the `conn_state_array` table are
  `"IDLE"`, `"CONNECT"`, `"ACTIVE"`, `"OPEN SENT"`, `"OPEN CONFIRM"`, `"ESTABLISHED"` — note the
  space, and note that this order is *not* the FSM state order inside `bgp_conn` (see §4).
  **VERIFIED** `[conn.c]` (`conn_state_array` initialiser).
- `BgpT_Packet_Type`: `None`=0, `Open`=1, `KeepAlive`=2, `Update`=3, `Notification`=4. **These are
  also the codes that go on the wire**, because each packet format's `Type` field carries this enum
  value as its default and the receive path reads that field straight into a `BgpT_Packet_Type`
  (§3.3, §7). **They are not the RFC's codes** (RFC 4271: OPEN 1, UPDATE 2, NOTIFICATION 3,
  KEEPALIVE 4), so OPNET's UPDATE and KEEPALIVE type codes are swapped relative to the standard and
  NOTIFICATION is 4 instead of 3. **VERIFIED** `[pk]` (the four `Type` field defaults are 1, 3, 2
  and 4 for OPEN, UPDATE, KEEPALIVE and NOTIFICATION), `[bgp.c]` (`Receive` reads `"Type"` into
  `received_packet_type`).
- `BgpT_State` (the speaker's coarse state, used when handling external-route indications):
  `BgpC_State_Init`=0, `BgpC_State_Init_Too`=1, `BgpC_State_Node_Failure`=2, `BgpC_State_Active`=3.
- `BgpT_Timer_Type`: `Connect_Retry`=0, `Hold`=1, `Keep_Alive`=2, `Restart`=3.
- `BgpT_Error_Code`: `Message_Header`=0, `Open_Message`=1, `Update_Message`=2, `Hold_Time_Expiry`=3,
  `FSM`=4, `Max_Retries`=5, `Tcp_Abort`=6, `Fast_Fallover`=7, `Cease`=8. **The first five match RFC
  4271 error codes 1..5 shifted down by one; codes 5..8 are OPNET inventions** (RFC 4271 has only
  codes 1..6, with 6 = Cease).
- `BgpT_Conn_Type`: `None`=0, `Ibgp`=1, `Ebgp`=2, `Confed_Ebgp`=3; printable `"NONE"`, `"IBGP"`,
  `"EBGP"`, `"CONFED_EBGP"`. **VERIFIED** `[conn.c]` (`conn_type_array`).
- `BgpT_Neighbor_Type`: `None`=0, `Client`=1, `Non_Client`=2 (route-reflector client status).
- `BgpT_Path_Origin`: `Igp`=0, `Egp`=1, `Incomplete`=2.
- `BgpT_Path_Seg_Type`: `As_Set`=0, `As_Sequence`=1, `As_Confed_Set`=2, `As_Confed_Sequence`=3.
  **These ordinals are not the RFC's wire codes** (RFC 4271: AS_SET 1, AS_SEQUENCE 2; RFC 5065:
  AS_CONFED_SEQUENCE 3, AS_CONFED_SET 4).
- `BgpT_Route_Table_Type`: `RIB_In`=0, `RIB_Out`=1, `Loc_RIB`=2.
- `BgpT_Accept_Status`: `Failure`=0, `Success`=1.
- `BgpT_Update_Dir`: `In`=0, `Out`=1.
- `BgpT_Rtmap_Match_Property`: `None`=0, `IpAddress`=1, `AsPath`=2, `Community`=3.
- `BgpT_Rtmap_Set_Attr`: `None`=0, `LocalPref`=1, `Med`=2, `DegreeOfPref`=3, `Community`=4.
- `BgpT_Rtmap_Set_Oper`: `SetAs`=0, `AddTo`=1, `SubtractFrom`=2.
- `BgpT_Match_Condition`: `Equals`=0, `Contains`=1, `StartsWith`=2, `EndsWith`=3.
- `BgpT_Path_Match_Condition`: `Contains`=1, `StartsWith`=2, `EndsWith`=3 (note: starts at 1).
- `BgpT_Rtmap_Action`: `Permit`=0, `Deny`=1, `Default`=2.
- `BgpT_Ext_Com_Type`: `Route_Origin`=0, `Route_Target`=1.
- `BgpT_Tcp_Conn_Status`: aliases of the TCP API indication codes — `None`=`TCPC_IND_NONE`,
  `OpenRequested`=`TCPC_IND_SEG_FWD`, `Established`=`TCPC_IND_ESTAB`, `Closed`=`TCPC_IND_CLOSED`,
  `Aborted`=`TCPC_IND_ABORTED`, `Fin_Received`=`TCPC_IND_FIN_RECEIVED`.

### 2.6 Per-address-family connection flags

Bit positions in `BgpT_Conn_Addr_Family_Info.flags`. **VERIFIED** `[bgp.h]`.

| flag | bit | meaning |
|---|---|---|
| `BGPC_CONN_AF_FLAG_SEND_COMM_EBGP` | 0 | send standard communities to an eBGP peer |
| `BGPC_CONN_AF_FLAG_SEND_COMM_IBGP` | 1 | send standard communities to an iBGP peer |
| `BGPC_CONN_AF_FLAG_SEND_EXTCOMM_EBGP` | 2 | send extended communities to an eBGP peer |
| `BGPC_CONN_AF_FLAG_SEND_EXTCOMM_IBGP` | 3 | send extended communities to an iBGP peer |
| `BGPC_CONN_AF_FLAG_NHS` | 4 | next-hop-self |
| `BGPC_CONN_AF_FLAG_DIO` | 5 | default-information-originate |
| `BGPC_CONN_AF_FLAG_RR_CLIENT` | 6 | this peer is a route-reflector client |
| `BGPC_CONN_AF_FLAG_CLI_TO_CLI_REFL` | 7 | client-to-client reflection enabled |

### 2.7 Bit sizes used when building path attributes

These are the sizes the model charges for each attribute when it computes the UPDATE packet size.
**VERIFIED** `[bgp.h]`.

| constant | bits | what it covers |
|---|---|---|
| `BGPC_PATH_ATTR_TYPE_SIZE` | 16 | attribute flags octet + type-code octet |
| `BGPC_PATH_ATTR_LENGTH_SIZE` | 8 | attribute length — the model never uses the 2-octet extended form |
| `BGPC_SEGMENT_TYPE_SIZE` | 8 | AS-path segment type |
| `BGPC_SEGMENT_LENGTH_SIZE` | 8 | AS-path segment length |
| `BGPC_AS_NUMBER_SIZE` | 16 | one AS number — **2-octet AS numbers only** |
| `BGPC_IPV4_NEXT_HOP_SIZE` | 32 | |
| `BGPC_IPV6_NEXT_HOP_SIZE` | 128 | |
| `BGPC_LOCAL_PREF_SIZE` | 32 | |
| `BGPC_MED_SIZE` | 32 | |
| `BGPC_PATH_ORIGIN_SIZE` | 32 | **charged as 4 octets although the RFC value is 1 octet** |
| `BGPC_ORIGINATOR_ID_SIZE` | 32 | |
| `BGPC_CLUSTER_ID_SIZE` | 32 | one cluster-list entry |
| `BGPC_STD_COMM_NUMBER_SIZE` | 32 | one standard community |
| `BGPC_EXT_COMM_NUMBER_SIZE` | 64 | one extended community |
| `BGPC_PREFIX_LEN_SIZE` | 8 | the prefix-length octet of an NLRI entry |
| `BGPC_MP_AFI_SAFI_SIZE` | 24 | AFI (2 octets) + SAFI (1 octet) |
| `BGPC_MP_NEXT_HOP_LEN_SIZE` | 8 | |
| `BGPC_MP_RTE_DIST_SIZE` | 64 | route distinguisher |
| `BGPC_MP_NLRI_LEN_SIZE` | 8 | |
| `BGPC_MP_VPNV4_NLRI_LABEL_SIZE` | 24 | the MPLS label in a VPNv4 NLRI |

### 2.8 MRAI hash key sizes

The delayed-advertisement store is a binary hash per address family, keyed by raw prefix bytes.
**VERIFIED** `[bgp.h]`.

| constant | bytes | key content |
|---|---|---|
| `IPV4_MRAI_HASH_KEY_SIZE` | 8 | 32-bit address + 32-bit mask |
| `VPNV4_MRAI_HASH_KEY_SIZE` | 16 | 64-bit prefix + 64-bit route distinguisher |
| `IPV6_MRAI_HASH_KEY_SIZE` | 16 | 128-bit address |
| `MAX_MRAI_KEY_BUFFER_DIM` | 4 | key buffer measured in `int`s (16 bytes) |

### 2.9 Packet-format names

`BGPC_OPEN_PACKET` = `"bgp_open_packet"`, `BGPC_UPDATE_PACKET` = `"bgp_update_packet"`,
`BGPC_KEEPALIVE_PACKET` = `"bgp_keepalive_packet"`, `BGPC_NOTIFICATION_PACKET` =
`"bgp_notification_packet"`. **VERIFIED** `[bgp.h]`.

---

## 3. `bgp` — root/speaker process state table

The speaker FSM has **12 states**, numbered 0..11 in the generated code. All **VERIFIED** `[bgp.c]`
(the `FSM_STATE_ENTER_*` / `FSM_CASE_TRANSIT` / `FSM_TRANSIT_FORCE` block, read in full).

| # | state name | forced? | role |
|---|---|---|---|
| 0 | `Init` | unforced | reads the attribute tree, registers statistics, allocates the Loc-RIB, decides whether BGP is enabled |
| 5 | `Init_too` | unforced | waits for the start interrupt; absorbs early IGP route indications |
| 1 | `Create_Connection` | forced | reads the `network` statements, arms the periodic scan, opens the passive listen, creates one `bgp_conn` child per configured neighbour, and **only then** turns on delivery of the node's failure and recovery events (`op_intrpt_enable` with `OPC_INTRPT_FAIL`, then with `OPC_INTRPT_RECOVER`) — so `NODE_FAILURE` and `RECOVERY` cannot fire before BGP has started |
| 2 | `Active` | unforced | the idle/dispatch state — the only state that blocks waiting for work |
| 11 | `Receive` | forced | pulls one packet off the TCP stream, reads its `Type`, fills `BgpT_Intrpt_Info` |
| 4 | `Data Arrival` | forced | dispatch for OPEN / KEEPALIVE / NOTIFICATION: collision check, then invoke the child |
| 6 | `Update Message` | forced | dispatch for UPDATE: invoke the child, then run the decision process and propagate |
| 3 | `Open Indication` | forced | a peer is doing the active open towards us: accept or reject |
| 9 | `Open Confirm` | forced | every other TCP indication (established / closed / aborted / FIN); the only place a `bgp_conn` child is ever destroyed |
| 8 | `Node failure` | unforced | the node failed; wait out the router hold time, then recover |
| 7 | `Import_rte_table` | unforced | the "import routing table" simulation mode; a self-loop that never leaves |
| 10 | `Disabled` | unforced | BGP not enabled on this node; a self-loop that never leaves |

### 3.1 Transition conditions

The condition names are macros in the header block. **VERIFIED** `[bgp.c]`.

| condition | true when |
|---|---|
| `ENABLED` | the `disabled` state variable is false |
| `disabled` | the `disabled` state variable is true (lower-case: it is the variable itself, used directly as a condition) |
| `IMPORT_TABLE` | remote interrupt, code `IP_IMPORT_TABLE`, and the simulation-wide import/export flag equals `IP_RTE_TABLE_IMPORT` |
| `BGP_START` | self interrupt with code `BGPC_PROCESS_START` **or** a recovery interrupt whose source is this node and whose time is **strictly** later than the configured start time (`op_sim_time () > start_time`) — one that lands exactly at the start time takes `Init_too`'s default self-loop, and the start interrupt of the same instant is what starts BGP |
| `IP_RTE_IND` | process **or** remote interrupt with code `IPC_EXT_RTE_REMOTE_INTRPT_CODE`, and the import/export flag is not "import" — an IGP/redistribution route change |
| `BGP_CHILD_IND` | process interrupt with any code other than `IPC_EXT_RTE_REMOTE_INTRPT_CODE` — a child reporting back |
| `TCP_OPEN_IND` | remote interrupt with code `TCPC_IND_CONNECT_REQUEST` |
| `TCP_INTRPT` | remote interrupt with code `TCPC_IND_NONE` |
| `TCP_PK_RCVD` | stream interrupt (any) |
| `BGP_MESSAGE` | stream interrupt, pending-packet count non-zero, and the decoded type is **not** UPDATE |
| `UPDATE_RCVD` | stream interrupt, pending-packet count non-zero, and the decoded type **is** UPDATE |
| `PROCESSING_DONE` | the pending-packet count has reached 0 |
| `NODE_FAILURE` | interrupt type is failure |
| `RECOVERY` | interrupt type is recover |
| `SELF_RECOVERY` | `RECOVERY` and the interrupt source is this node |
| `NEED_TO_WAIT` | defined as "simulated time since the failure is ≤ the router hold time", but **never used**: see §3.8 and the dead-code table of §18 |
| `RESTART` | self interrupt with code `BGPC_RECOVERY_WAIT_EXPIRY` |
| `FAST_EXTERNAL_FALLOVER` | remote interrupt whose code is below `IPC_OBSERVER_INTRPT_LIMIT` — an IP-observer link-state notification |

### 3.2 Transition table

**VERIFIED** `[bgp.c]`; the `tr_*` names are the model's own transition labels.

| from | condition | action | to | label |
|---|---|---|---|---|
| `Init` | `ENABLED && !IMPORT_TABLE` | — | `Init_too` | `tr_50` |
| `Init` | `ENABLED && IMPORT_TABLE` | — | `Import_rte_table` | `tr_116` |
| `Init` | `disabled` | `rtr_id_log` (write the "no router ID" log) | `Disabled` | `tr_51` |
| `Init_too` | `BGP_START` | — | `Create_Connection` | `tr_52` |
| `Init_too` | `IP_RTE_IND` | `bgp_ext_rte_ind_handle(BgpC_State_Init_Too)` | `Init_too` | `tr_584` |
| `Init_too` | default | — | `Init_too` | `tr_586` |
| `Create_Connection` | (forced) | — | `Active` | `tr_7` |
| `Active` | `TCP_OPEN_IND` | — | `Open Indication` | `tr_69` |
| `Active` | `TCP_INTRPT` | — | `Open Confirm` | `tr_74` |
| `Active` | `NODE_FAILURE` | — | `Node failure` | `tr_569` |
| `Active` | `BGP_CHILD_IND` | — | `Active` | `tr_89` |
| `Active` | `IP_RTE_IND` | `bgp_ext_rte_ind_handle(BgpC_State_Active)` | `Active` | `tr_583` |
| `Active` | `FAST_EXTERNAL_FALLOVER` | `bgp_fast_fail_notify(code)` | `Active` | `tr_101` |
| `Active` | `TCP_PK_RCVD` | — | `Receive` | `tr_51_0` |
| `Receive` | `BGP_MESSAGE` | — | `Data Arrival` | `tr_43` |
| `Receive` | `UPDATE_RCVD` | — | `Update Message` | `tr_99` |
| `Receive` | `PROCESSING_DONE` | — | `Active` | `tr_51_1` |
| `Data Arrival` | (forced) | decrement the pending-packet count | `Receive` | `tr_44` |
| `Update Message` | (forced) | decrement the pending-packet count | `Receive` | `tr_45` |
| `Open Indication` | (forced) | — | `Active` | `tr_70` |
| `Open Confirm` | (forced) | — | `Active` | `tr_594` |
| `Node failure` | `RESTART` | `bgp_node_recovery_handle()` | `Active` | `tr_577` |
| `Node failure` | default | — | `Node failure` | `tr_580` |
| `Import_rte_table` | (forced) | — | `Import_rte_table` | `tr_23` |
| `Disabled` | (forced) | — | `Disabled` | `tr_22` |

The ordering of the conditions within a state matters: the generated code evaluates them in the
order shown and takes the first that is true (`FSM_INIT_COND` then successive `FSM_TEST_COND`), so
e.g. in `Active` a `TCP_OPEN_IND` wins over `TCP_INTRPT`, and `TCP_PK_RCVD` is the last resort for
stream interrupts. **VERIFIED** `[bgp.c]`.

#### 3.2.1 `Active`'s executives (added by the `bgp` module)

The table above shows the `BGP_CHILD_IND` transition with no action, which is correct — the work
is in `Active`'s **exit** executives, which the original draft did not describe at all. Without
them a session torn down by its own hold timer leaves its routes in the Loc-RIB for ever, because
nothing processes the withdrawal list the child parked. **VERIFIED** `[bgp.c]` (`Active`'s
`state2_exit_exec` block, read in full):

```
intrpt_type = interrupt type
if intrpt_type is stream:
    num_pkts = transport_ici."packet count"        # what drives the Receive loop, 3.3
elif intrpt_type is process and intrpt_code != IPC_EXT_RTE_REMOTE_INTRPT_CODE:
    # The interrupt CODE is the calling peer id (4.4 pokes the parent with it).
    calling_peer_id = intrpt_code
    conn = connection whose peer_id == calling_peer_id
    if conn.unreachable_rte_exists:
        conn.unreachable_rte_exists = false
        process_unfeasible_routes(conn.unreachable_rte_list, calling_peer_id)
        if that list is now empty: free it and set it to none
        n = size of the speaker's new_rte_list
        if n > 0 or conn.unreachable_rte_list != none:
            propagate_new_routes(conn.unreachable_rte_list, n, calling_peer_id)
            drain n entries from the head of new_rte_list
            destroy the withdrawal list and set it to none
```

`Active`'s **enter** executives only refresh the debugger tag. **VERIFIED** `[bgp.c]`.

### 3.3 The receive loop

`Receive` / `Data Arrival` / `Update Message` form a loop that drains **all** packets TCP handed up
in one indication. The count comes from the TCP ICI, is held in `num_pkts`, is decremented by the
transition action out of `Data Arrival` and `Update Message`, and when it reaches zero the
`Receive` state destroys the transport ICI and the FSM returns to `Active`. **VERIFIED** `[bgp.c]`
(`Receive` enter execs, and the two `num_pkts--` transition actions).

Pseudocode of `Receive`:

```
on enter Receive:
    if num_pkts > 0:
        pk      = take one packet from the input stream
        type    = pk.field("Type")                 # the wire type code, see §7.1
        shared_intrpt_info.msg_pkptr = pk
        shared_intrpt_info.msg_type  = type
        total_size = pk.total_size_bits()
    else:
        destroy the saved transport ICI
```

### 3.4 `Data Arrival` (OPEN, KEEPALIVE, NOTIFICATION)

**VERIFIED** `[bgp.c]`. Pseudocode in our own words:

```
conn_id = transport_ici.conn_id
conn    = connection whose tcp_connection_id == conn_id
if conn is none:
    # A half-closed TCP connection can still deliver data after the child died.
    # Do NOT treat this as a fatal error; just drop the packet.
    continue_processing = false
else:
    update "traffic received" statistics with total_size and the message type
    if type == OPEN:
        remote_bgp_id = pk.field("BGP Identifier")
        dup = find_duplicate_connection(remote_bgp_id, conn.locally_initiated)
        if dup is not none:
            continue_processing = collision_clear(conn, dup)
if continue_processing:
    invoke the child process of conn, handing it shared_intrpt_info
    if conn.unreachable_rte_exists:
        process_unfeasible_routes(conn.unreachable_rte_list, conn.peer_id)
        if the list is now empty:
            free the list, set it to none
        else:
            n = size of the speaker's new-route list
            propagate_new_routes(conn.unreachable_rte_list, n, conn.peer_id)
        conn.unreachable_rte_exists = false
        remove the first n entries from the new-route list (without freeing the entries,
            because the route tables still reference them)
else:
    destroy the packet
```

### 3.5 Connection collision resolution

`find_duplicate_connection(remote_bgp_id, locally_initiated)` scans the connection list and returns
the first connection whose learned `neighbor_bgp_id` equals `remote_bgp_id` **and** whose
`locally_initiated` flag is the *opposite* of the caller's. A BGP identifier of 0.0.0.0 never
matches. **VERIFIED** `[bgp.c]` `bgp_duplicate_connection_find`.

`collision_clear(new, dup)` returns whether the OPEN just received should still be processed.
**VERIFIED** `[bgp.c]` `bgp_neighbor_connection_collision_clear`:

```
if dup.state == OpenConfirm:
    if dup.neighbor_bgp_id > my_bgp_id:
        # the peer's identifier is larger, so the connection WE opened loses
        if new.locally_initiated:
            if dup.neighbor_as_number == 0: copy policy from new into dup
            dup.neighbor_ip_address = copy of new.neighbor_ip_address
            close(new);  return false
        else:
            if new.neighbor_as_number == 0: copy policy from dup into new
            new.neighbor_ip_address = copy of dup.neighbor_ip_address
            close(dup);  return true
    else:
        # our identifier is larger (or equal), so the connection the PEER opened loses
        if new.locally_initiated:
            close(dup);  return true
        else:
            close(new);  return false
elif dup.state == Established:
    # the newer connection always loses against an established one
    if new.locally_initiated:
        if dup.neighbor_as_number == 0: copy policy from new into dup
        dup.neighbor_ip_address = copy of new.neighbor_ip_address
    close(new);  return false
else:
    return true          # any other state: not a real collision
```

"Copy policy from X into Y" is `bgp_neighbor_policy_info_copy(X, Y)`, the same function the
inbound-open path of §3.6 calls: the whole per-address-family block (flags, weight, MRAI interval,
the filters and the default-originate policy, with a fresh and empty MRAI store), the VRF name, the
connection flags, the route-file name, the hold and keepalive timers, and the update source when
the source has one. It does **not** copy `neighbor_as_number` -- that is the guard's own quantity,
and "still the default" is precisely how the code tells that the copy has not been made yet. A port
that copies only the AS number leaves the surviving connection with no route maps, no filters, no
administrative weight and the default MRAI and timers. **VERIFIED** `[bgp.c]`
`bgp_neighbor_policy_info_copy`, read in full.

Two things a reimplementation must copy exactly, because they are deviations:

- The comparison is `dup.neighbor_bgp_id > my_bgp_id`, strictly greater. On an exact tie the local
  identifier is treated as the winner and the peer-initiated connection is closed. **VERIFIED**
  `[bgp.c]`.
- Only `OpenConfirm` and `Established` are treated as collision states. RFC 4271 also resolves
  collisions in `OpenSent`. **VERIFIED** `[bgp.c]` (the `else` branch returns "keep processing").

`close(conn)` sends the child a process interrupt with code `BGPC_DUPLICATE_CONN_CLOSE`, which the
child turns into the `CLOSE_DUP_CONN` condition (§4.1) and answers with a NOTIFICATION carrying
error code `BgpC_Error_Code_Cease` before closing TCP. **VERIFIED** `[bgp.c]` (`BGPC_DUPLICATE_CONN_CLOSE`
definition), `[conn.c]` (`CLOSE_DUP_CONN`, `OPEN_SENT`/`OPEN_CONFIRM` exit execs).

### 3.6 `Open Indication` (inbound active open from the peer)

**VERIFIED** `[bgp.c]`:

```
ici = the TCP open-indication ICI
remote_addr = ici."rem addr";  conn_id = ici."conn id"      # failure here is fatal
conn = connection whose tcp_connection_id == conn_id
if conn is none:
    dup = a configured connection whose neighbour address equals remote_addr
    if dup is not none:
        conn = new connection record (remote_addr, dup.neighbor_as_number,
                                      the passive TCP handle)
        conn.peer_id = ++next_avail_peer_id      # the speaker's counter, never reused
        copy dup's policy, send-community, next-hop-self and filter settings into conn
        if dup.state == Idle:
            remove dup from the connection list BY ITS LIST INDEX and destroy its child
            # otherwise the periodic scan would keep re-awakening IDLE duplicates
        conn.tcp_connection_id  = conn_id
        conn.locally_initiated  = false
        conn.prohandle = create child process "bgp_conn" with conn as its data
        invoke that child once (with no argument memory) so it runs its Init state
        append conn to the connection list
        schedule, at the current time, a procedure call that re-arms the passive listen
        ici."accept status" = TCPC_IND_CONNXN_ACCEPT
    else:
        ici."accept status" = TCPC_IND_CONNXN_REJECT
        write the "unmatched connection request" warning log
```

So **an inbound session is accepted only from an address that is already configured as a
neighbour**; there is no "listen to anybody" mode. **VERIFIED** `[bgp.c]`, `[log.h]`
(`bgp_unmatched_connection_request_received_warn`).

Two details of that pseudo-code are easy to get wrong, and both matter:

- **every** connection record, configured or accepted, takes its `peer_id` from the speaker's
  `next_avail_peer_id` counter, which is pre-incremented and never reused. Peer ids are the key for
  `bgp_conn_info_from_peer_id_get` (a child reports its withdrawals with its own peer id as the
  interrupt code, §3.4), for a route's `local_adv_receive_peer_id`, for the source-peer skip of
  §9.12 and for the Adj-RIB-Out ownership test of §9.11. Anything derived from the *current* size
  of the connection list would be reused, because records are removed -- here and in §3.7 --
  and two live connections sharing an id silently attribute one peer's routes and withdrawals to
  the other. **VERIFIED** `[bgp.c]` (`bgp_ptc_mem_create`, `bgp_sv_init`).
- the Idle duplicate is removed **by its position in the connection list**, which the lookup that
  found it returned. It is not looked up again by its TCP connection id: that id is
  `TCPC_CONN_ID_UNSPEC` on a record whose own active open never got a connection, so a second
  record in the same state would be matched and destroyed instead. **VERIFIED** `[bgp.c]`
  (`bgp_connection_exists` returns the index, and `op_prg_list_remove` takes it).

### 3.7 `Open Confirm` (every other TCP indication)

Despite the name this state has nothing to do with the BGP `OPEN_CONFIRM` state. It is where the
speaker handles **any** TCP remote indication whose code is `TCPC_IND_NONE` — in practice a
connection-established, closed or aborted status. **VERIFIED** `[bgp.c]` state 9, read in full:

```
ici = the interrupt's ICI                       # absent ⇒ simulation ends
conn_id     = ici."conn_id"
tcp_status  = ici."status"
conn = connection whose tcp_connection_id == conn_id
if conn is none:
    (do nothing — the superseded fatal-error call is commented out, because a failed link or node
     can leave TCP sending indications for connections BGP no longer has)
elif tcp_status is Closed or Aborted:
    if conn.state != Idle:
        invoke the child with no argument memory
        if conn.unreachable_rte_exists:
            process_unfeasible_routes(conn.unreachable_rte_list, conn.peer_id)
            if that list is now empty: free it and set it to none
            n = size of the speaker's new_rte_list
            if n > 0 or conn.unreachable_rte_list != none:
                propagate_new_routes(conn.unreachable_rte_list, n, conn.peer_id)
                drain n entries from the head of new_rte_list
                destroy the withdrawal list and set it to none
    if conn.state == Idle and conn.error_code == Cease:
        delete the connection and destroy its child process
elif tcp_status is Fin_Received:
    (do nothing)
else:
    invoke the child with no argument memory
destroy the transport ICI
```

Two facts a port must keep:

- **This is the only place a `bgp_conn` child is ever destroyed.** The child is reaped only when it
  is already in `IDLE` **and** its recorded error code is `Cease`. **Correction (`bgp` module):**
  the original draft read that as "i.e. it was closed by collision resolution", but `Cease` is also
  what the **catch-all** teardown branch of §4.4 records, which is the branch an AS mismatch
  (§4.11) or a peer reset takes. So those connections are reaped too, and an AS mismatch is
  terminal: the connection record disappears rather than retrying. A child that went to `IDLE` with
  any other error code is kept alive so it can retry. **VERIFIED** `[bgp.c]` (the guarded
  `bgp_neighbor_connection_delete` call) and `[conn.c]` (the `else` branch that writes `Cease`).
- A `Fin_Received` indication is swallowed here, so a peer's half-close does not reach the child at
  all. **VERIFIED** `[bgp.c]`.

`bgp_neighbor_connection_delete(conn_id)` scans the connection list for that TCP connection id,
removes the entry and destroys the process. **VERIFIED** `[bgp.c]` line 2295.

### 3.8 Node failure and recovery

On `NODE_FAILURE` the speaker enters `Node failure` and stays there, looping on the default
transition, until a self interrupt with code `BGPC_RECOVERY_WAIT_EXPIRY` arrives
(`RESTART`), at which point `bgp_node_recovery_handle()` runs and the FSM returns to `Active`.
`NEED_TO_WAIT` plays no part in that: the macro is defined and **never referenced** (see the dead
code table of §18), and the state's only transition conditions are `RESTART` and the default.

**The enter executives are wrapped in `if (0.0 == failure_time)`, so the whole body runs only on
the FIRST failure.** In that body, in order:

1. `failure_time = op_sim_time()`.
2. Every Loc-RIB entry whose `local_adv_receive_peer_id >= BGPC_INITIAL_PEER_ID` -- i.e. every
   route a peer advertised -- is deleted, and `bgp_update_ip_tables(..., delete_required = TRUE,
   ...)` takes it out of IP as well. A route this router generated itself (a `network` statement or
   a redistributed route, both with a negative peer id) is KEPT, because nothing would put it back.
3. Every connection whose state is **not** `Idle` is invoked, which drives its child to `IDLE`. An
   `Idle` child is deliberately not invoked: its own `IDLE` exit executives would stop the Restart
   timer it is sitting on (§4.5).
4. Every connection's Adj-RIB-In **and** Adj-RIB-Out are cleared, whatever state it was in.

**VERIFIED** `[bgp.c]` (state 8 enter executives, read in full).

The exit executives decide what the interrupt means:

- `SELF_RECOVERY` (a recover interrupt from this node) schedules the wait:
  `restart_time = MAX(failure_time + rtr_hold_time_sec, op_sim_time() + 70)`, as a self interrupt
  with code `BGPC_RECOVERY_WAIT_EXPIRY`, and keeps the event handle. The first term is "long enough
  for every peer to have noticed the failure"; the **70 s** second term is a hard-coded allowance
  for the IGP to reconverge after the recovery, and it dominates whenever the node comes back later
  than `failure_time + hold - 70`.
- `NODE_FAILURE` (the node fails again while the wait is pending) cancels that event if it is still
  valid, and **leaves `failure_time` alone** -- the reference says so explicitly. Without the
  cancel the pending event would pull the speaker back to `Active` while the node is down.
- `RESTART` re-opens the passive TCP listen and resets `failure_time = 0.0`. The transition itself
  runs `bgp_node_recovery_handle()`, which walks the connection list and, for every connection
  whose state is `Idle`:
  - resets `tcp_connection_id` to `TCPC_CONN_ID_UNSPEC` and `neighbor_bgp_id` to the default
    address, so a fresh transport and a fresh identity are negotiated;
  - sets `locally_initiated = TRUE` -- the reference gives its reason: a connection collision after
    the recovery would otherwise resolve against this record. This is also what lets a record that
    the *peer* originally opened re-open at all (see §12.4);
  - invokes the child **directly**, inside the recovery-wait interrupt, so the child's `RECOVERY`
    condition sees that interrupt's own type and code.

  **VERIFIED** `[bgp.c]` `bgp_node_recovery_handle`, read in full.
- a stream interrupt pulls the packet off the stream, destroys it and writes the
  "packet being ignored" log entry; `IP_RTE_IND` is handled with the state argument
  `BgpC_State_Node_Failure`.

**VERIFIED** `[bgp.c]` (state 8 exit executives, read in full).

---

## 4. `bgp_conn` — per-peer connection FSM

Seven states, numbered 0..6. **VERIFIED** `[conn.c]` (FSM block read in full).

| # | FSM state name | `BgpT_Connection_State` it writes | printable name | forced? |
|---|---|---|---|---|
| 6 | `Init` | — (runs `bgp_conn_sv_init`) | — | forced, entry state |
| 0 | `IDLE` | `BgpC_Connection_State_Idle` | `"IDLE"` | unforced |
| 1 | `CONNECT` | `BgpC_Connection_State_Connect` | `"CONNECT"` | unforced |
| 4 | `ACTIVE` | `BgpC_Connection_State_Active` | `"ACTIVE"` | unforced |
| 3 | `OPEN_SENT` | `BgpC_Connection_State_OpenSent` | `"OPEN SENT"` | unforced |
| 2 | `OPEN_CONFIRM` | `BgpC_Connection_State_OpenConfirm` | `"OPEN CONFIRM"` | unforced |
| 5 | `ESTABLISHED` | `BgpC_Connection_State_Established` | `"ESTABLISHED"` | unforced |

Note the FSM state numbers and the enum ordinals disagree (`ACTIVE` is FSM state 4 but enum value
2; `OPEN_SENT` is FSM state 3 and enum value 3; `OPEN_CONFIRM` is FSM state 2 but enum value 4).
Our port should key everything off the enum, since that is what the parent reads out of the shared
record. **VERIFIED** `[bgp.h] [conn.c]`.

There is **no `OpenSent` → `OpenConfirm` via KEEPALIVE** and **no explicit RFC "Connect" collision
state**; the shape is RFC 4271's six states plus a forced `Init`.

### 4.1 Transition conditions

Every condition is a macro over three inputs: the interrupt type, the interrupt code, and
`transp_conn_status` (the TCP indication read out of the interrupt's ICI). All **VERIFIED**
`[conn.c]` header block.

| condition | definition |
|---|---|
| `RESTART` | self interrupt, code `BGPC_RESTART_TIMER_EXPIRY` |
| `RECOVERY` | recover interrupt **or** self interrupt with code `BGPC_RECOVERY_WAIT_EXPIRY` **or** `SCAN_FOUND_NEIGHBOR_UP_AGAIN` |
| `SCAN_FOUND_NEIGHBOR_UP_AGAIN` | procedure interrupt, code `BGPC_SCAN_NEIGHBOR_DOWN` |
| `KEEP_ALIVE_TIMER_EXPIRY` | self interrupt, code `BGPC_KEEP_ALIVE_TIMER_EXPIRY` |
| `HOLD_TIMER_EXPIRY` | self interrupt, code `BGPC_HOLD_TIMER_EXPIRY` |
| `CONNECT_RETRY_TIMER_EXPIRY` | self interrupt, code `BGPC_CONNECT_RETRY_TIMER_EXPIRY`, **and not** `MAX_RETRY_COUNT_REACHED` |
| `MAX_RETRY_COUNT_REACHED` | `connect_retry_count > 3` **and** the TCP status is not `Established` |
| `ERROR_NOTIFICATION` | the decoded message type is NOTIFICATION |
| `AS_NUMBER_MISMATCH` | the `as_number_mismatch` local flag was set in this invocation |
| `NODE_FAILURE` | failure interrupt |
| `FAST_FALLOVER` | interrupt code equals `IPC_INTRPT_TYPE_LINK_FAIL` (note: the type is **not** checked) |
| `CLOSE_DUP_CONN` | process interrupt, code `BGPC_DUPLICATE_CONN_CLOSE` |
| `ERROR` | `ERROR_NOTIFICATION` ∨ `HOLD_TIMER_EXPIRY` ∨ `CLOSE_DUP_CONN` ∨ `unexpected_signal_received` ∨ `AS_NUMBER_MISMATCH` ∨ `NODE_FAILURE` ∨ `FAST_FALLOVER` |
| `OPEN` | decoded type is OPEN **and not** `AS_NUMBER_MISMATCH` |
| `KEEP_ALIVE` | decoded type is KEEPALIVE |
| `UPDATE` | decoded type is UPDATE |
| `ACCEPTABILITY_FAILURE` | `acceptability_status == BgpC_Accept_Failure` |
| `OPEN_ACCEPTABLE` | `OPEN` and `acceptability_status == BgpC_Accept_Success` |
| `TCP_CONN_ESTABLISHED` | TCP status is `Established` **and** the interrupt is a remote interrupt |
| `TCP_CONN_FAILURE` | TCP status is `Aborted` or `Closed`, the interrupt is remote, **and not** `MAX_RETRY_COUNT_REACHED` |
| `TCP_ABORT` | TCP status is `Aborted` **and** the interrupt is remote |
| `JITTER` | `1 − U(0, 0.25)`. `op_dist_uniform(x)` draws from [0, x), so the multiplier lies in **(0.75, 1.0]** — 1.0 is attainable, 0.75 is not |
| `LOCAL_INTF_FIND` | the transition *action* that resolves the local interface address |

`UPDATE`, `ACCEPTABILITY_FAILURE` and `OPEN_ACCEPTABLE` are defined but **never used in any
transition condition** — the FSM block tests only the conditions listed in §4.2. `OPEN_ACCEPTABLE`
in particular means OPNET does **not** model OPEN parameter acceptability as an FSM event: the only
acceptability check performed is the AS-number comparison inside `OPEN_SENT`'s exit executives.
**VERIFIED** `[conn.c]` — `grep` of the FSM block shows `FSM_INIT_COND`/`FSM_TEST_COND` using only
`RESTART || RECOVERY`, `TCP_CONN_FAILURE`, `TCP_CONN_ESTABLISHED`, `CONNECT_RETRY_TIMER_EXPIRY`,
`ERROR || MAX_RETRY_COUNT_REACHED`, `ERROR || TCP_ABORT`, `KEEP_ALIVE`, `OPEN`, `ERROR`,
`NODE_FAILURE` and `default`.

### 4.2 Transition table (the complete FSM)

**VERIFIED** `[conn.c]`. Conditions inside a state are evaluated top to bottom; the first true one
wins.

| from | # | condition | action | to | label |
|---|---|---|---|---|---|
| `Init` | 6 | (forced, default) | — | `CONNECT` | `tr_36` |
| `IDLE` | 0 | `RESTART \|\| RECOVERY` | — | `CONNECT` | `tr_50` |
| `IDLE` | 0 | default | — | `IDLE` | `tr_58` |
| `CONNECT` | 1 | `TCP_CONN_FAILURE` | — | `ACTIVE` | `tr_13` |
| `CONNECT` | 1 | `TCP_CONN_ESTABLISHED` | `LOCAL_INTF_FIND` | `OPEN_SENT` | `tr_16` |
| `CONNECT` | 1 | `CONNECT_RETRY_TIMER_EXPIRY` | — | `CONNECT` | `tr_34` |
| `CONNECT` | 1 | `ERROR \|\| MAX_RETRY_COUNT_REACHED` | — | `IDLE` | `tr_52` |
| `ACTIVE` | 4 | `CONNECT_RETRY_TIMER_EXPIRY` | — | `CONNECT` | `tr_15` |
| `ACTIVE` | 4 | `TCP_CONN_ESTABLISHED` | `LOCAL_INTF_FIND` | `OPEN_SENT` | `tr_47` |
| `ACTIVE` | 4 | `NODE_FAILURE` | — | `IDLE` | `tr_60` |
| `OPEN_SENT` | 3 | `OPEN` | — | `OPEN_CONFIRM` | `tr_9` |
| `OPEN_SENT` | 3 | `ERROR` | — | `IDLE` | `tr_18` |
| `OPEN_SENT` | 3 | `TCP_CONN_FAILURE` | — | `ACTIVE` | `tr_46` |
| `OPEN_CONFIRM` | 2 | `ERROR \|\| TCP_ABORT` | — | `IDLE` | `tr_10` |
| `OPEN_CONFIRM` | 2 | `KEEP_ALIVE` | — | `ESTABLISHED` | `tr_19` |
| `ESTABLISHED` | 5 | `ERROR \|\| TCP_ABORT` | — | `IDLE` | `tr_20` |
| `ESTABLISHED` | 5 | default | — | `ESTABLISHED` | `tr_21` |

Important structural consequences, all **VERIFIED** `[conn.c]`:

- `ACTIVE` has **no** `ERROR` transition. A NOTIFICATION, a hold-timer expiry or a duplicate-close
  request received in `ACTIVE` is not handled by a transition at all; only the connect-retry timer,
  a successful TCP establishment and node failure move the FSM out of `ACTIVE`.
- There is no transition out of `ESTABLISHED` on `TCP_CONN_FAILURE` as such; a TCP close is caught
  by `ERROR || TCP_ABORT` only when the status is `Aborted`. A clean `Closed` indication in
  `ESTABLISHED` falls through to the default self-loop.
- `OPEN_CONFIRM` has no default transition, so an interrupt that matches neither condition is an
  FSM error at run time.
- `IDLE` is left only on `RESTART || RECOVERY`, i.e. on the 60-second restart timer, on node
  recovery, or when the periodic scan says the neighbour became reachable again.

### 4.3 `Init` state

Runs `bgp_conn_sv_init()` once and immediately falls through to `CONNECT`. **VERIFIED** `[conn.c]`.

### 4.4 `IDLE` enter executives

The whole body runs only when the *previous* state was not already `Idle`. **VERIFIED** `[conn.c]`:

```
if conn.state != Idle:                     # i.e. this is a real teardown
    connect_retry_count = 0
    stop ConnectRetry, KeepAlive and Hold timers
    if (self interrupt with HOLD_TIMER_EXPIRY) or (remote interrupt with IPC_INTRPT_TYPE_LINK_FAIL):
        if HOLD_TIMER_EXPIRY:
            send NOTIFICATION(error = Hold_Time_Expiry)
            conn.error_code = Hold_Time_Expiry
        else:
            # fast external fallover: the link is already down, sending a
            # NOTIFICATION would be pointless, so none is sent
            conn.error_code = Fast_Fallover
        close the TCP connection
        conn.unreachable_rte_list = withdraw_all_exchanged_routes()
        if that list is not none:
            conn.unreachable_rte_exists = true
            poke the PARENT with a process interrupt at the current time, code = my peer id
        if conn.locally_initiated:
            start the Restart timer (60 s)
    elif MAX_RETRY_COUNT_REACHED:               # DEAD: see the correction below
        conn.error_code = Max_Retries           # nothing to withdraw
    elif interrupt type is failure:
        (do nothing)
    elif remote interrupt with code BGPC_TCP_ABORT:
        stop the Hold timer
        conn.unreachable_rte_list = withdraw_all_exchanged_routes()
        if not empty: conn.unreachable_rte_exists = true
        conn.error_code = Tcp_Abort
        if conn.locally_initiated: start the Restart timer
    elif ERROR_NOTIFICATION:                    # a NOTIFICATION came in from the peer
        close the TCP connection
        conn.unreachable_rte_list = withdraw_all_exchanged_routes()
        if not empty:
            conn.unreachable_rte_exists = true
            poke the PARENT with a process interrupt at the current time, code = my peer id
        if conn.locally_initiated: start the Restart timer
    else:                                       # collision close, or peer reset
        stop the Hold timer
        conn.unreachable_rte_list = withdraw_all_exchanged_routes()
        if not empty: conn.unreachable_rte_exists = true
        conn.error_code = Cease
        # NOTE: no Restart timer in this branch
conn.state = Idle
```

**Correction (`bgp` module, verified against `[conn.c]`): the `MAX_RETRY_COUNT_REACHED` branch of
these enter executives is unreachable.** `connect_retry_count = 0` is the *first* statement of the
body, and `MAX_RETRY_COUNT_REACHED` is `connect_retry_count > 3 && status != Established`, so by the
time the branch chain is evaluated the counter is 0 and the condition is false. The consequences,
all **VERIFIED** `[conn.c]` (the reset at the top of the `state0_enter_exec` block precedes the
`else if (MAX_RETRY_COUNT_REACHED)` test):

- `BgpC_Error_Code_Max_Retries` is **never** recorded anywhere (correcting §7.5.1, which lists it
  among the codes that are "only ever recorded");
- a give-up after the retry cap takes the **TCP-abort** branch instead, because the interrupt that
  carried the FSM into `IDLE` is the transport's abort indication, so the error code is `Tcp_Abort`
  and the routes are withdrawn;
- and that branch **does** arm the Restart timer when this node opened actively, so the connection
  comes back to `CONNECT` 60 s later and the whole retry cycle repeats. §18.3 row 20's "after the
  cap the session stays in `IDLE` for good unless recovery or the periodic scan revives it" is
  therefore wrong.

Three asymmetries a reimplementation must reproduce exactly:

1. The **TCP-abort** and the **else (cease)** branches set `unreachable_rte_exists` but do **not**
   schedule the parent interrupt; the hold-timer/fallover and the notification branches do. In the
   abort/cease cases the parent learns about the withdrawal because it is the parent that invoked the
   child in the first place and checks the flag right after the invocation returns (§3.4).
2. The Restart timer is armed **only** when this node was the active opener.
3. The `else` branch (collision close / peer reset) does **not** arm the Restart timer at all, so a
   connection closed for collision never retries on its own.

**VERIFIED** `[conn.c]` IDLE enter execs.

`withdraw_all_exchanged_routes()` is `bgp_conn_all_exchanged_rte_withdraw()`. It returns
**`OPC_NIL`, not an empty list**, when the Adj-RIB-In held no routes — every `if` above is a
null test, not an emptiness test — and when it does build a list it drains the Adj-RIB-In from the
head while inserting at the head of the result, so **the withdrawal list is the reverse of the
Adj-RIB-In's prefix-sorted order**. That ordering reaches the wire (§9.12 puts the whole list on
one UPDATE) and therefore has to be reproduced. **VERIFIED** `[conn.c]`
`bgp_conn_all_exchanged_rte_withdraw`.

### 4.5 `IDLE` exit executives

**VERIFIED** `[conn.c]`:

```
if not (RESTART or RECOVERY):
    info = argument memory (fatal error if absent)
    if the interrupt is a stream interrupt: destroy info.msg_pkptr
    elif the interrupt is a failure interrupt: stop the Restart timer
    # anything else received in IDLE is simply ignored
else:
    stop the Restart timer
    conn.tcp_connection_id = TCPC_CONN_ID_UNSPEC   # force a fresh TCP connection
```

### 4.6 `CONNECT` enter executives

**VERIFIED** `[conn.c]`:

```
conn.state = Connect
if conn.tcp_connection_id == TCPC_CONN_ID_UNSPEC
   or interrupt code == BGPC_CONNECT_RETRY_TIMER_EXPIRY:
    options = TCP default connection-open options
    options.local_addr = conn.update_source_addr
    conn.tcp_connection_id = tcp_open_active(handle, conn.neighbor_ip_address,
                                             remote port 179, options, routing_instance)
    start the ConnectRetry timer
    connect_retry_count += 1
```

So the active open is attempted on entry to `CONNECT` **and** on every `CONNECT → CONNECT`
self-loop caused by the ConnectRetry timer, but **not** when the FSM re-enters `CONNECT` with a TCP
connection id already assigned (which happens after a recovery). **VERIFIED** `[conn.c]`.

### 4.7 `CONNECT` exit executives

**VERIFIED** `[conn.c]`:

```
if self interrupt with BGPC_CONNECT_RETRY_TIMER_EXPIRY:
    is_connect_retry_timer_set = false
    if MAX_RETRY_COUNT_REACHED:
        write the "max connect retry count reached" log for this neighbour
elif NODE_FAILURE:
    stop the ConnectRetry timer
else:
    stop the ConnectRetry timer
    transp_conn_status = interrupt_ici."status"
    # Established -> go to OPEN_SENT; Aborted/Closed -> log if the retry cap was hit
```

### 4.8 `ACTIVE` enter executives

**VERIFIED** `[conn.c]`:

```
conn.state = Active
if the Hold timer is set: stop it
start the ConnectRetry timer
write the "transport open unsuccessful" log, naming the neighbour and the ConnectRetry value
```

Note `ACTIVE` here does **not** mean "listening"; it is entered after a failed outbound open and its
only job is to wait out the ConnectRetry timer and try again. Unlike RFC 4271 it does not reset the
TCP connection id, so the retry re-uses whatever id was there unless the retry-timer condition
forces a new open (§4.6). **VERIFIED** `[conn.c]`.

### 4.9 `ACTIVE` exit executives

**VERIFIED** `[conn.c]`:

```
if self interrupt with BGPC_CONNECT_RETRY_TIMER_EXPIRY:
    is_connect_retry_timer_set = false
else:
    stop the ConnectRetry timer
    if the interrupt is remote: transp_conn_status = interrupt_ici."status"
```

### 4.10 `OPEN_SENT` enter executives

**VERIFIED** `[conn.c]`:

```
conn.state = OpenSent
tell TCP to receive one packet                     # the model pulls one message at a time
if conn.neighbor_as_number != 0  or  my_confed_id == -1:
    send_open_message()
hold_timer = schedule self interrupt at now + 240 s with code BGPC_HOLD_TIMER_EXPIRY
is_hold_timer_set = true
connect_retry_count = 0
```

Two deliberate deviations, both **VERIFIED** `[conn.c]`:

- The initial Hold timer is hard-coded to `BGPC_INITIAL_HOLD_TIMER_VALUE` = 240 s and is scheduled
  directly, bypassing `bgp_timer_start`. That bypass matters: it means the initial Hold timer is
  armed **even when the simulation-efficiency mode is on**, whereas `bgp_timer_start` would have
  skipped it (§5.3).
- If the peer AS is unknown (configured as 0) **and** this router is in a confederation, the OPEN is
  **not** sent here. It is sent later, from `OPEN_SENT`'s exit executives, once the peer's OPEN has
  revealed the remote AS — because only then can the model decide whether to advertise its member-AS
  number or the confederation identifier. The model's own comment calls this a deviation from the
  RFC that lets a session come up with only one end configured.

### 4.11 `OPEN_SENT` exit executives

**VERIFIED** `[conn.c]`:

```
if CLOSE_DUP_CONN:
    send NOTIFICATION(Cease); close TCP
else switch on interrupt type:
  stream:
    info = argument memory (fatal if absent)
    pk = info.msg_pkptr;  type = info.msg_type
    tell TCP to receive one more packet
    if type == OPEN:
        incoming_hold_time = pk."Hold Time"
        remote_as          = pk."My Autonomous System"
        conn.neighbor_bgp_id = pk."BGP Identifier"
        if conn.neighbor_as_number == 0 and remote_as != 0:
            conn.neighbor_as_number = remote_as
            recompute conn.bgp_connection_type           # see §11.1
            if my_confed_id != -1: send_open_message()   # the deferred OPEN
        if remote_as != conn.neighbor_as_number or remote_as == 0:
            send NOTIFICATION(Cease)                     # NOT an OPEN-message error code
            close TCP
            write the "AS number mismatch" log
            as_number_mismatch = true
            destroy pk;  break
        negotiate_hold_time(incoming_hold_time)          # §5.4
    elif type != NOTIFICATION:
        unexpected_signal_received = true
    destroy pk
  failure, self:
    (nothing; the transition takes the FSM to IDLE)
  remote:
    transp_conn_status = interrupt_ici."status"
  default:
    fatal error
```

Note the AS mismatch is reported with error code `Cease`, not with an OPEN-message error and the
"Bad Peer AS" subcode the RFC specifies. **VERIFIED** `[conn.c]`.

### 4.12 `OPEN_CONFIRM` enter executives

**VERIFIED** `[conn.c]`:

```
conn.state = OpenConfirm
send a KEEPALIVE                     # this also (re)starts the KeepAlive timer, §5.2
reset the Hold timer                 # stop then start, with the negotiated hold time
```

### 4.13 `OPEN_CONFIRM` exit executives

**VERIFIED** `[conn.c]`:

```
if CLOSE_DUP_CONN:
    send NOTIFICATION(Cease); close TCP
else switch on interrupt type:
  stream:
    info = argument memory (fatal if absent)
    pk = info.msg_pkptr;  type = info.msg_type
    tell TCP to receive one more packet
    if type is neither KEEPALIVE nor NOTIFICATION:
        unexpected_signal_received = true
    destroy pk
  failure, self: (nothing)
  remote: transp_conn_status = interrupt_ici."status"
  default: fatal error
```

### 4.14 `ESTABLISHED` enter executives

The body runs **only on the `OPEN_CONFIRM → ESTABLISHED` edge**, which the code detects by testing
that the mirrored state is still `OpenConfirm`. On the `ESTABLISHED → ESTABLISHED` self-loop nothing
happens. **VERIFIED** `[conn.c]`:

```
if conn.state == OpenConfirm:
    conn.state = Established
    if the local copy of the neighbour address differs from conn.neighbor_ip_address:
        adopt conn.neighbor_ip_address        # a collision may have changed it
    if conn.local_info.external_as_node:
        advertise the routes listed in the peer's route file     # §14.3
    else:
        advertise the whole Loc-RIB                              # the initial table dump
    reset the KeepAlive timer
    reset the Hold timer
```

### 4.15 `ESTABLISHED` exit executives

**VERIFIED** `[conn.c]`:

```
switch on interrupt type:
  process:
      handle_new_route_indication()      # the parent says the Loc-RIB changed, or a
                                         # peer's hold timer expired and routes went away
  remote:
      if interrupt code == IPC_INTRPT_TYPE_LINK_FAIL:
          (nothing; FAST_FALLOVER makes ERROR true and we leave for IDLE)
      else:
          tcp_conn_id = interrupt_ici."conn_id"
          if tcp_conn_id == conn.tcp_connection_id:
              transp_conn_status = interrupt_ici."status"
          else:
              handle_new_route_indication()   # some OTHER peer's TCP went down
  stream, procedure:
      info = argument memory
      if info is none:
          handle_new_route_indication()       # another peer received an UPDATE, or an
                                              # MRAI-delayed UPDATE is now due
      else:
          pk = info.msg_pkptr;  type = info.msg_type
          tell TCP to receive one more packet
          if type == UPDATE:
              handle_update_message(pk)
              reset the Hold timer
          elif type == KEEPALIVE:
              reset the Hold timer
          destroy pk
  failure, self: (nothing)
  default: fatal error
```

Two facts worth highlighting:

- A **NOTIFICATION** received in `ESTABLISHED` is not *acted on* in the exit executives: it is
  caught purely by the `ERROR` condition (`ERROR_NOTIFICATION`) and the FSM leaves for `IDLE`,
  where the teardown is done. **Correction (`bgp` module):** the original draft added that "the
  packet is therefore destroyed in `IDLE`'s exit executives on the next invocation, not here",
  which is wrong twice over — the stream branch's `op_pk_destroy` is **unconditional**, so the
  packet is freed right here whatever its type, and `IDLE`'s exit executives could not free it
  anyway because the next invocation carries different argument memory. **VERIFIED** `[conn.c]`
  (the `op_pk_destroy` at the end of the stream branch, outside the type tests).
- The Hold timer is reset by UPDATE and KEEPALIVE but **not** by a NOTIFICATION or by an OPEN.
  **VERIFIED** `[conn.c]`.

---

## 5. Timers

There are **four** per-connection timers plus the MRAI machinery. All **VERIFIED** `[conn.c]`
(`bgp_timer_start`, `bgp_timer_stop`, `bgp_conn_timer_reset`) and `[bgp.h]`.

| timer | enum | interrupt code | expiry time | jitter | survives efficiency mode? |
|---|---|---|---|---|---|
| ConnectRetry | `BgpC_Timer_Connect_Retry` | `BGPC_CONNECT_RETRY_TIMER_EXPIRY` (−12) | now + `conn.connect_retry_timer_value` | none | yes |
| Hold | `BgpC_Timer_Hold` | `BGPC_HOLD_TIMER_EXPIRY` (−14) | now + `conn.hold_timer_value` | none | **no** |
| KeepAlive | `BgpC_Timer_Keep_Alive` | `BGPC_KEEP_ALIVE_TIMER_EXPIRY` (−13) | now + `conn.keepalive_timer_sec` × `JITTER` | `JITTER` = 1 − U(0, 0.25) | **no** |
| Restart | `BgpC_Timer_Restart` | `BGPC_RESTART_TIMER_EXPIRY` (−17) | now + 60 s (hard-coded `RESTART_TIMER_VALUE`) | none | yes |

### 5.1 Double-arm is a fatal error

`bgp_timer_start` for ConnectRetry, Hold and KeepAlive first checks whether the stored event handle
is still valid; if it is, **and** the interrupt currently being handled is not that timer's own
expiry, the model aborts the simulation with a fatal error. Our port should assert the same
invariant, because any schedule-over-a-live-timer is a model bug, not a tolerated case. The Restart
timer has no such check. **VERIFIED** `[conn.c]` `bgp_timer_start`.

`bgp_timer_stop` cancels only if the "is set" boolean is true **and** the handle is valid **and**
(for ConnectRetry, Hold, Restart) the event is still pending. For KeepAlive the pending check is
omitted. It always clears the "is set" boolean afterwards. **VERIFIED** `[conn.c]`.

`bgp_conn_timer_reset(t)` is exactly `stop(t); start(t)`. **VERIFIED** `[conn.c]`.

### 5.2 KeepAlive is scheduled as a *callback*, not a self interrupt

ConnectRetry, Hold and Restart are plain self interrupts (`op_intrpt_schedule_self`), so their
expiry drives the FSM. KeepAlive is scheduled with `op_intrpt_schedule_call`, i.e. the kernel calls
`bgp_conn_keep_alive_message_send` directly at the expiry time **without invoking the FSM**. That
function sends a KEEPALIVE message, updates the statistics, and then re-arms the KeepAlive timer
itself. Consequence for our port: the keepalive cadence is a self-rescheduling callback outside the
FSM, and `KEEP_ALIVE_TIMER_EXPIRY` never actually appears as an FSM event. **VERIFIED** `[conn.c]`
(`bgp_timer_start` case `BgpC_Timer_Keep_Alive`, `bgp_conn_keep_alive_message_send`).

### 5.3 Simulation-efficiency mode

A simulation-level flag `bgp_sim_efficiency_enabled` suppresses the Hold and KeepAlive timers
entirely (`bgp_timer_start` returns immediately for both). ConnectRetry and Restart are unaffected,
and the 240-second initial Hold timer armed in `OPEN_SENT` is unaffected too because it bypasses
`bgp_timer_start`. **VERIFIED** `[conn.c]`.

### 5.4 Hold-time and keepalive negotiation

**VERIFIED** `[conn.c]` `bgp_neighbor_hold_time_value_set`:

```
negotiate_hold_time(incoming):
    if incoming == hold_time: return
    old = hold_time
    hold_time = min(incoming, hold_time)
    if hold_time != old:
        write the "hold timer value changed" log (old, new, neighbour address)
        keepalive_time = min(hold_time / 3.0, keepalive_time)
```

Notes a reimplementation must match:

- The keepalive interval is recomputed **only when the hold time actually decreased**. If the peer
  advertised a *larger* hold time, nothing changes at all.
- The new keepalive is the minimum of one third of the negotiated hold time and the locally
  configured keepalive — it is never raised.
- There is **no** special handling of a negotiated hold time of 0 (RFC 4271 says 0 disables both
  timers). A hold time of 0 would schedule a hold timer at the current time. **UNVERIFIED** as a
  behaviour (I did not run it); what is **VERIFIED** is that the code contains no zero check.

### 5.5 MinRouteAdvertisementInterval (MRAI)

MRAI is **per connection per address family**, held in
`BgpT_Conn_Addr_Family_Info.mrai_timer_value` together with a per-family binary hash
`mrai_delayed_rte_hash_ptr` of prefixes whose advertisement is being held back. **VERIFIED**
`[bgp.h]`.

| fact | value |
|---|---|
| eBGP MRAI default | **30.0 s** |
| iBGP MRAI default | **5.0 s** |
| where configured | per address family (`Min Route Advertisement Interval` on the address-family attribute), falling back to a per-router value, falling back to the 30/5 defaults; on an IOS-XR-style node it is a neighbour-level session attribute instead and all families share it |
| jitter added each time | `op_dist_uniform(BGPC_MRAI_TIMER_JITTER)` = U(0, 0.001) s, **added**, not multiplied |
| compliance result codes | `BGPC_MRAI_COMPLIANT` = true, `BGPC_MRAI_NONCOMPLIANT` = false |

**VERIFIED** `[bgp.c]` (the MRAI attribute-parsing block: `mrai_time_sec` defaults to −1, is read
from the address-family attribute if present, falls back to the router-level value, then to
`(conn type is Ebgp) ? 30.0 : 5.0`), `[bgp.h]` (`BGPC_MRAI_TIMER_JITTER`, the compliance codes).

`BGPC_MRAI_TIMER_FOR_IBGP` = 30 exists in the header but **is dead**: the only line that would have
used it, in `bgp_connection_type_set`, is commented out with a note that the override is tentatively
disabled for iBGP. The effective iBGP MRAI is therefore the 5-second default, not 30.
**VERIFIED** `[conn.c]` line 1807 (the commented-out assignment), and a repository-wide grep for the
constant finds no live use.

The hash key is built by
`bgp_support_mrai_hash_key_create` from the prefix bytes, with the per-family key sizes of §2.8;
separate hashes per family are used precisely because the key lengths differ. **VERIFIED**
`[bgp.h]` (comment on the key-size constants), `[defs.h]` (the function's signature),
`[sup.c]` (`bgp_support_mrai_hash_key_create` at line 5300, `bgp_support_mrai_elem_insert` /
`_access` / `_route_copy` / `_route_destroy` around lines 4655–4800, and
`bgp_support_mrai_delayed_process` at line 4102).

When an MRAI-delayed advertisement becomes due, `bgp_support_mrai_delayed_process` runs as a
procedure callback and the child's `ESTABLISHED` exit executives see a stream/procedure interrupt
with **no** argument memory, which they route to `handle_new_route_indication()`. That is how a
delayed UPDATE finally goes out. **VERIFIED** `[conn.c]` (`ESTABLISHED` exit execs comment and the
`info is none` branch), `[sup.c]` (`bgp_support_mrai_delayed_process`).

#### 5.5.1 The compliance check

`bgp_support_rte_mrai_timer_check(conn, rte)` — **VERIFIED** `[sup.c]` around line 4190:

```
h = lookup rte.dest_prefix in conn.af_info[family].mrai_delayed_rte_hash
if h is none:
    h = new element
    h.earliest_mrai_compliant_time = now + mrai_timer_value + U(0, 0.001)
    h.rte_entry_ptr = none
    insert h into the hash keyed by the prefix
    return COMPLIANT                      # the FIRST advertisement is always allowed
if h.earliest_mrai_compliant_time <= now:
    h.earliest_mrai_compliant_time = now + mrai_timer_value + U(0, 0.001)
    return COMPLIANT
# not compliant: stash the route and make sure a send event is pending for the
# earliest compliant time; if one is already pending, update the route it carries
return NONCOMPLIANT
```

Two consequences for an implementation and for tests:

- **The first advertisement of a prefix to a peer is never delayed**, and the clock starts at that
  moment. So the initial table dump goes out immediately and the *second* change to each prefix is
  the first one that can be held.
- When a route is delayed and a newer route for the same prefix arrives before the timer fires, the
  pending event's payload is **replaced**, not queued. Only the newest route is ever sent. That is
  the whole point of MRAI and it must be reproduced, not approximated with a queue.

Withdrawals bypass the delay store: `bgp_support_mrai_delayed_rtes_purge(conn, withdrawn_list)`
removes any pending delayed advertisement for a prefix that is being withdrawn, so a withdrawal is
never queued behind an advertisement of the same prefix. **VERIFIED** `[defs.h] [sup.c]`
(`bgp_support_mrai_delayed_rtes_purge`, line 1319).

### 5.6 Timer-to-state cross reference

**VERIFIED** `[conn.c]`:

| state | timers running on entry |
|---|---|
| `IDLE` | Restart (only if `locally_initiated` and the teardown reason was hold-expiry, fallover, TCP abort or NOTIFICATION) |
| `CONNECT` | ConnectRetry |
| `ACTIVE` | ConnectRetry (Hold explicitly stopped) |
| `OPEN_SENT` | Hold = 240 s fixed |
| `OPEN_CONFIRM` | Hold = negotiated, KeepAlive (armed by the KEEPALIVE send) |
| `ESTABLISHED` | Hold and KeepAlive, both reset on entry |

---

## 6. TCP transport: how the peer session is opened

BGP rides on the TCP application API (`tcp_api_v3.h`), not on a socket abstraction of its own. All
**VERIFIED** as cited.

| fact | value | source |
|---|---|---|
| reserved port | `TCPC_BGP_RESERVED_PORT` = **179** | `include/tcp_api_v3.h` line 61, read directly |
| application registration | the speaker calls `tcp_app_register(bgp_my_objid)` once, in `Init`'s exit executives, and keeps the returned handle | `[bgp.c]` |
| passive open | `tcp_connection_open_with_options(&passive_handle, INETC_ADDRESS_INVALID, TCPC_PORT_UNSPEC, TCPC_COMMAND_OPEN_PASSIVE, options)` with `options.local_port = 179` | `[bgp.c]` `bgp_passive_transport_conn_open` |
| active open | `tcp_connection_open_with_options_core(&child_handle, neighbour_address, 179, TCPC_COMMAND_OPEN_ACTIVE, options, routing_instance)` with `options.local_addr = conn.update_source_addr` | `[conn.c]` `CONNECT` enter execs |
| receive pacing | the child issues `tcp_receive_command_send(handle, 1)` — **one packet at a time** — on entering `OPEN_SENT` and again after every message it consumes | `[conn.c]` |
| send | `tcp_data_send(handle, pk)` for all four message types | `[conn.c]` |
| close | `tcp_connection_close(handle)` | `[conn.c]` |

### 6.1 The passive listen is single-shot and re-armed

The speaker opens exactly one passive connection in `Create_Connection`. Every time an inbound
connection is accepted in `Open Indication`, it schedules a **procedure call at the current
simulated time** to `bgp_passive_transport_conn_open` again, which re-arms the listen. So at any
instant there is at most one outstanding passive open, and a second simultaneous inbound connection
cannot be accepted until the re-arm callback has run. **VERIFIED** `[bgp.c]` (`Open Indication`
enter execs, `bgp_passive_transport_conn_open`).

### 6.2 ICI fields BGP reads from TCP

**VERIFIED** `[bgp.c] [conn.c]` (`op_ici_attr_get` call sites):

| ICI attribute | read by | used for |
|---|---|---|
| `"status"` | child, in `CONNECT`/`ACTIVE`/`OPEN_SENT`/`OPEN_CONFIRM`/`ESTABLISHED` exit execs | the `BgpT_Tcp_Conn_Status` value that drives `TCP_CONN_ESTABLISHED` / `TCP_CONN_FAILURE` / `TCP_ABORT` |
| `"conn_id"` | speaker in `Data Arrival`; child in `ESTABLISHED` | map an indication or a data stream onto the right connection |
| `"rem addr"` | speaker in `Open Indication` | the peer address of an inbound open |
| `"conn id"` (with a space) | speaker in `Open Indication` | the connection id of an inbound open |
| `"accept status"` | speaker writes it in `Open Indication` | `TCPC_IND_CONNXN_ACCEPT` or `TCPC_IND_CONNXN_REJECT` |

Note the inconsistent spelling: the open-indication ICI uses `"conn id"` with a space while the
data/status ICI uses `"conn_id"` with an underscore. Our port should keep two distinct names if it
wants to be able to read OPNET traces, but internally one field is enough. **VERIFIED** `[bgp.c]`.

### 6.3 Which side opens

Both. Each configured neighbour gets a child that performs an active open from `CONNECT`, and the
speaker simultaneously listens on 179. That is exactly why the collision-resolution path of §3.5
exists. The `locally_initiated` flag on the connection record distinguishes the two.
**VERIFIED** `[bgp.c] [conn.c]`.

### 6.4 Source address selection

The local address used for the TCP connection **and** as the NEXT_HOP advertised out of this peer is
`conn.update_source_addr`. It is set from the `Update Source` neighbour attribute (default
`Not Used`); its value is either the name of one of this node's interfaces or an address written
out in full, and the two strings
`Default` and `Not Used` both mean "leave it unset", in which case `update_source_addr` is the
invalid address until TCP is up.

`bgp_conn_local_interface_address_find()` then does **not** search the interface table for a match
against the peer address — its own comment says it does, but the code does something simpler and a
port must copy the code, not the comment. **VERIFIED** `[conn.c]`
(`bgp_conn_local_interface_address_find`, read in full):

```
if conn.update_source_addr is a valid address:
    return                                   # an Update Source was configured; nothing to do
conn.update_source_addr = tcp_connection_local_addr_get(tcp_handle)
if that address does not resolve to a local interface:
    write the "no local interface" log       # and leave the address as it is
```

So when `Update Source` is not configured the source address is **whatever local address TCP chose
for the connection**, and the interface lookup is only a validity check whose sole effect is the log
entry. There is no loopback preference and no iBGP special case anywhere in this function.
**VERIFIED** `[conn.c]`, `[log.h]` (`bgp_conn_no_local_interface_log_write`).

`LOCAL_INTF_FIND` runs as the *transition action* on both edges into `OPEN_SENT`
(`CONNECT → OPEN_SENT` and `ACTIVE → OPEN_SENT`), i.e. after TCP is up and before the OPEN is built.
**VERIFIED** `[conn.c]` (the two `FSM_CASE_TRANSIT` entries carry `LOCAL_INTF_FIND`).

### 6.5 Half-closed connections

The speaker deliberately tolerates data arriving for a connection it no longer has: if no connection
matches the ICI's `conn_id` in `Data Arrival`, it sets `continue_processing = false` and destroys the
packet instead of aborting the simulation. Its commentary explains why: once the child has asked TCP to close, a lost FIN can leave the
connection half-closed, and the far end is then entitled to keep sending. Our port must do
the same — drop, do not assert. **VERIFIED** `[bgp.c]` `Data Arrival` enter execs.

---

## 7. Packet formats, field by field

Four packet formats. Each `.pk.m` file is binary; I decoded it with `strings -n 1 -t d` and verified
the record layout by hex-dumping two field records (`xxd -s 1530` and `-s 3230` on
`bgp_open_packet.pk.m`), which showed each field as the ordered slot sequence *name, comment, data
type, byte order, size-in-bits, default value, set/unset, …*. An empty default-value slot prints
nothing, which is why some fields show one number and others two. All field tables below are
**VERIFIED** `[pk]`.

"set / unset" is the field's initial state in a newly created packet: a `set` field has a value the
moment `op_pk_create_fmt` returns, an `unset` field must be assigned before it can be read.

### 7.1 Header fields common to all four messages

Every format begins with the same three fields, in this order:

| # | field name | data type | byte order | size (bits) | default | state |
|---|---|---|---|---|---|---|
| 0 | `Marker` | information | signed, big endian | **128** | — | set |
| 1 | `Length` | integer | signed, big endian | **16** | — | set |
| 2 | `Type` | integer | signed, big endian | **8** | per message, below | set |

Header total: 152 bits = **19 octets**, which matches RFC 4271 exactly. `Marker` is an
`information` field, i.e. it occupies bits but carries no value — the model never writes or reads it,
so authentication-by-marker is not modelled. **VERIFIED** `[pk]` (type `information`, and no
`op_pk_nfd_set/get` on `"Marker"` anywhere in `[bgp.c] [conn.c]`).

`Length` is likewise never written by the model — the real packet size comes from
`op_pk_bulk_size_set` on UPDATE and from the format's fixed sizes otherwise. **VERIFIED**
`[conn.c]` (no `"Length"` access; `op_pk_bulk_size_set` in `bgp_conn_update_message_send`).

`Type` default values, i.e. the wire codes OPNET uses:

| message | `Type` | RFC 4271 code | matches? |
|---|---|---|---|
| OPEN | **1** | 1 | yes |
| UPDATE | **3** | 2 | **no** |
| KEEPALIVE | **2** | 4 | **no** |
| NOTIFICATION | **4** | 3 | **no** |

### 7.2 `bgp_keepalive_packet`

| # | field | type | size (bits) | default | state |
|---|---|---|---|---|---|
| 0 | `Marker` | information | 128 | — | set |
| 1 | `Length` | integer | 16 | — | set |
| 2 | `Type` | integer | 8 | 2 | set |

Total **152 bits (19 octets)**, no payload. The model's own comment in
`bgp_conn_keep_alive_message_send` states the 19-octet header with no data. **VERIFIED** `[pk]`,
`[conn.c]`.

### 7.3 `bgp_open_packet`

Fields in file (field-index) order:

| # | field | type | byte order | size (bits) | default | state |
|---|---|---|---|---|---|---|
| 0 | `Marker` | information | signed, big endian | 128 | — | set |
| 1 | `Length` | integer | signed, big endian | 16 | — | set |
| 2 | `Type` | integer | signed, big endian | 8 | **1** | set |
| 3 | `Version` | integer | signed, big endian | **16** | — | set |
| 4 | `My Autonomous System` | integer | signed, big endian | **16** | 0 | set |
| 5 | `Hold Time` | **floating point** | big endian | **16** | — | set |
| 6 | `BGP Identifier` | integer | signed, big endian | **32** | — | set |
| 7 | `Optional Prameter Length` | integer | signed, big endian | **0** | — | unset |
| 8 | `Optional Parameters` | structure | signed, big endian | **0** | — | unset |

Total charged size: 128+16+8+16+16+16+32+0+0 = **232 bits (29 octets)**. RFC 4271's OPEN with no
optional parameters is 29 octets too, but it gets there differently: the RFC uses 1 octet of
Version, 2 of My AS, 2 of Hold Time, 4 of Identifier and 1 of Opt Param Len (19+10 = 29), whereas
OPNET uses 2 octets of Version and charges nothing for the optional-parameter length. The totals
coincide by accident. **VERIFIED** `[pk]` arithmetic.

Facts a reimplementation must copy:

- **`Hold Time` is a floating-point field, 16 bits wide.** It carries seconds as a real number, not
  as a 16-bit unsigned integer of seconds. The code reads it into a `double`
  (`op_pk_nfd_get(pk, "Hold Time", &incoming_hold_time)` where the variable is `double`).
  **VERIFIED** `[pk]` (type `floating point`, byte order `big endian` with no "signed"),
  `[conn.c]`.
- **`My Autonomous System` and `BGP Identifier` carry unsigned quantities that their decoded
  "signed, big endian" slots cannot hold** — an AS number up to 65535 and a whole IPv4 address. On
  the reference an AS above 32767, or an identifier above 127.255.255.255, therefore wraps when the
  field is read back as a signed integer. Added by the `bgp` module, which declares both fields
  unsigned at the reference's widths so the value round-trips; nothing in either process model ever
  reads these fields as negative, so the choice is invisible except for AS numbers and identifiers
  in the upper half of their range. **UNVERIFIED** as a run-time behaviour (what the reference does
  with AS 65001 was not observed); **VERIFIED** `[pk]` that the slots decode as signed and
  `[conn.c]` that the two fields are read into plain `int`s.
- `Optional Prameter Length` is spelled with that typo in the model, and must be spelled that way if
  we want trace/field-name compatibility. Both optional-parameter fields are 0 bits and unset; their
  field descriptions say optional parameters are not used.
- **There are no capability fields.** OPNET 14.5's OPEN carries no capability advertisement at all:
  no multiprotocol capability, no route-refresh, no 4-octet-AS capability. Multiprotocol support is
  configured statically per neighbour per address family instead (§15). **VERIFIED** `[pk]`
  (the field list above is the complete format).
- Only three OPEN fields are ever written: `My Autonomous System`, `Hold Time`, `BGP Identifier`.
  `Version` is never set, so it keeps the format's initial value. **VERIFIED** `[conn.c]`
  `bgp_open_message_send`.

`bgp_open_message_send` in pseudocode. **VERIFIED** `[conn.c]`:

```
pk = create("bgp_open_packet")
if my_confed_id != -1 and conn.bgp_connection_type == Ebgp:
    pk."My Autonomous System" = my_confed_id      # hide the member AS from outside
else:
    pk."My Autonomous System" = my_as_number
pk."Hold Time"      = conn.hold_timer_value
pk."BGP Identifier" = my_bgp_id
update "traffic sent" statistics with pk.total_size and type OPEN
tcp_data_send(handle, pk)
```

### 7.4 `bgp_update_packet`

| # | field | type | byte order | size (bits) | default | state |
|---|---|---|---|---|---|---|
| 0 | `Marker` | information | signed, big endian | 128 | — | set |
| 1 | `Length` | integer | signed, big endian | 16 | — | set |
| 2 | `Type` | integer | signed, big endian | 8 | **3** | set |
| 3 | `Withdrawn Rte Length` | integer | signed, big endian | **16** | 0 | set |
| 4 | `Withdrawn Routes` | structure | signed, big endian | **0** | — | unset |
| 5 | `Path Attrs Length` | integer | signed, big endian | **16** | 0 | set |
| 6 | `Path Attributes` | structure | signed, big endian | **0** | — | unset |
| 7 | `NLR Information` | structure | signed, big endian | **0** | — | unset |

Fixed charged size: 128+16+8+16+0+16+0+0 = **184 bits (23 octets)**. The variable part is **not** in
the fields; it is added with `op_pk_bulk_size_set(pk, bulk_size)` where `bulk_size` comes from
`bgp_support_update_size_bits_get` (§7.4.2). So an UPDATE's total size is 184 bits + the computed
bulk size. **VERIFIED** `[pk]`, `[conn.c]` `bgp_conn_update_message_send`.

The two length fields are explicitly decorative: their own field descriptions say they exist to model
the real packet's structure and size and are never updated or used by any BGP process.
**VERIFIED** `[pk]`, and no `op_pk_nfd_set` on either name in `[conn.c]`.

The three structure fields carry C data, not bits: each is set with the five-argument form of
`op_pk_nfd_set` (value, copy procedure, destroy procedure, size), so a packet copy deep-copies the
route lists and the path-attribute block. **VERIFIED** `[conn.c]`.

| field | value handed to the packet | copy proc | destroy proc |
|---|---|---|---|
| `Withdrawn Routes` | the withdrawn-prefix `List*` (of `BgpT_Mp_Prefix`) | `bgp_support_rte_list_copy` | `bgp_support_rte_list_destroy` |
| `Path Attributes` | a `BgpT_Path_Attrs_In_Pkt*` | `bgp_support_path_attrs_in_pkt_copy` | `bgp_support_path_attrs_in_pkt_destroy` |
| `NLR Information` | the NLRI prefix `List*` | `bgp_support_rte_list_copy` | `bgp_support_rte_list_destroy` |

#### 7.4.1 One prefix per UPDATE

The `NLR Information` field's own description states that an UPDATE carries at most one route. The
advertise path confirms it: `bgp_conn_rte_entry_advertise` builds a one-element NLRI list per route
entry, and `bgp_conn_local_tbl_advertise` loops over the Loc-RIB calling it once per route. So the
initial table dump to a new peer produces **one UPDATE per prefix**. **VERIFIED** `[pk]`,
`[conn.c]`.

The Loc-RIB is walked **from the end backwards** on the initial dump, deliberately, so that directly
connected BGP networks (which sort to the bottom of the table) are advertised before routes whose
NEXT_HOP lies in them — because synchronisation is always on in this model and a route whose next hop
is not yet reachable would be rejected by the receiver. **VERIFIED** `[conn.c]`
`bgp_conn_local_tbl_advertise`.

#### 7.4.2 UPDATE bulk-size formula

`bgp_support_update_size_bits_get(withdrawn, nlri, attrs_in_pkt)` returns, in bits:

```
size = 0
if withdrawn != none: size += prefix_list_bits(withdrawn)
if attrs_in_pkt != none: size += path_attr_bits(attrs_in_pkt)
if nlri != none: size += prefix_list_bits(nlri)
```

**VERIFIED** `[sup.c]` line 5581.

`prefix_list_bits(list)` — per prefix, by family. **VERIFIED** `[sup.c]`
`bgp_support_prefix_list_size_bits_get`:

| family | bits charged per prefix |
|---|---|
| IPv4 | 8 (prefix-length octet) + 8·⌈masklen/8⌉ |
| VPNv4 | 8 (length) + 24 (label) + 64 (route distinguisher) + 8·⌈masklen/8⌉ |
| IPv6 | 8 (length) + 8·⌈masklen/8⌉ |
| anything else | the simulation is terminated with an "unsupported address family" error |

Note the masklen used for an IPv6 prefix is still counted from an IPv4-style mask via
`inet_smask_length_count`, and the padding rule is the RFC's (pad the prefix to an octet boundary).

`path_attr_bits(attrs_in_pkt)` — **VERIFIED** `[sup.c]` `bgp_support_path_attr_size_bits_get`:

```
T = 16   # 2 octets: attribute flags + type code
L = 8    # 1 octet of length; the 2-octet extended form is never used
bits = 0
if base_path_attrs != none:
    bits += T + L + 32                                   # ORIGIN, charged as 4 octets
    if next_hop != 0.0.0.0:      bits += T + L + 32      # NEXT_HOP
    if local_pref != -1:         bits += T + L + 32      # LOCAL_PREF
    if local_pref != -1:         bits += T + L + 32      # MED   <-- see note
    bits += T + L                                        # AS_PATH header
    bits += num_segments * (8 + 8)                       # per-segment type + length
    for each segment: bits += 16 * segment.segment_length
    if cluster_list is non-empty:
        bits += T + L + 32 * len(cluster_list)           # CLUSTER_LIST
    if originator_id != 0.0.0.0:
        bits += T + L + 32                               # ORIGINATOR_ID
    if community_set != none:
        count std and ext communities in the one array
        if num_std > 0: bits += T + L + 32 * num_std     # COMMUNITIES
        if num_ext > 0: bits += T + L + 64 * num_std     # EXT_COMMUNITIES <-- see note
if mp_reach_nlri != none:
    bits += T + L + 24 + 8 + (32 if AFI==1 else 128)
    bits += prefix_list_bits(mp_reach_nlri.dest_mp_addr_lptr)
if mp_unreach_nlri != none:
    bits += T + L + 24
    bits += prefix_list_bits(mp_unreach_nlri.dest_mp_addr_lptr)
```

**Two defects in OPNET's own arithmetic that a 1:1 port has to decide about explicitly** — both
**VERIFIED** by reading `[sup.c]` `bgp_support_path_attr_size_bits_get`:

1. The MED term is guarded by `local_pref != BGPC_MULTI_EXIT_DISC_UNSET`, i.e. it tests
   **`local_pref`**, not `multi_exit_disc`. Since both "unset" sentinels are −1, the effect is that
   MED's 56 bits are charged whenever LOCAL_PREF is set and never charged when LOCAL_PREF is unset,
   regardless of whether MED is actually present.
2. The extended-communities term multiplies by **`num_std_comm`**, not `num_ext_comm`. If a route
   carries extended communities, their size is computed from the count of *standard* communities.

I recommend our implementation reproduce these bit-for-bit behind a flag (so the OPNET comparison
runs match) and compute the correct sizes by default, with the difference documented in the module's
own `bgp.md`. The flag matters only for packet-size statistics, never for protocol decisions.

#### 7.4.3 Multiprotocol translation before send

`bgp_support_create_path_attrs_for_update` runs on every UPDATE and decides whether the prefixes go
in the plain fields or inside MP_REACH/MP_UNREACH. **VERIFIED** `[sup.c]`:

```
withdrawn_in_pkt = withdrawn;  nlri_in_pkt = nlri
if withdrawn != none and family(withdrawn[0]) != IPv4:
    build MP_UNREACH_NLRI over the whole withdrawn list
    AFI/SAFI = (1, 128) for VPNv4, else (2, 1) for IPv6
    withdrawn_in_pkt = none
if nlri != none and family(nlri[0]) != IPv4:
    build MP_REACH_NLRI over the whole NLRI list
    AFI/SAFI = (1, 128) for VPNv4, else (2, 1) for IPv6
    nlri_in_pkt = none
    mp_reach.nhop_address = path_attrs.next_hop
    path_attrs.next_hop   = 0.0.0.0     # suppresses the base NEXT_HOP attribute
if any of (path_attrs, mp_reach, mp_unreach) is non-none:
    return {base_path_attrs, mp_reach, mp_unreach}
return none
```

The family of the **first** prefix in the list decides for the whole list; the code states the
assumption that one UPDATE's prefixes are all of one family. **VERIFIED** `[sup.c]`.

### 7.5 `bgp_notification_packet`

| # | field | type | byte order | size (bits) | default | state |
|---|---|---|---|---|---|---|
| 0 | `Marker` | information | signed, big endian | 128 | — | set |
| 1 | `Length` | integer | signed, big endian | 16 | — | set |
| 2 | `Type` | integer | signed, big endian | 8 | **4** | set |
| 3 | `Error Code` | integer | signed, big endian | **8** | 0 | set |
| 4 | `Error Subcode` | integer | signed, big endian | **8** | 0 | set |
| 5 | `Data` | integer | signed, big endian | **152** | — | set |

Total **320 bits (40 octets)**, always, regardless of the error. **VERIFIED** `[pk]` arithmetic.

- `Data` is a fixed 152-bit (19-octet) **integer** field, not a variable-length byte string. It is
  never written. 19 octets is exactly one BGP header, which is presumably why that width was chosen.
- `Error Subcode` exists in the format but **is never set by the model** — only `Error Code` is.
  So OPNET carries no RFC subcodes at all. **VERIFIED** `[conn.c]`
  `bgp_conn_notification_message_send` sets only `"Error Code"`.

#### 7.5.1 Error codes actually sent

The value written into `Error Code` is the `BgpT_Error_Code` ordinal (§2.5), which is **not** the RFC
numbering. Codes observed being sent:

| code | ordinal | sent when | source |
|---|---|---|---|
| `Hold_Time_Expiry` | 3 | the Hold timer expired in a non-IDLE state | `[conn.c]` IDLE enter execs |
| `Cease` | 8 | a duplicate connection is being closed on request from the parent; or the peer's OPEN carried a mismatched or zero AS number | `[conn.c]` `OPEN_SENT`/`OPEN_CONFIRM` exit execs |

Codes that are only ever **recorded** in `conn.error_code` and never put on the wire:
`Tcp_Abort` (6), `Fast_Fallover` (7), `Cease` (8, in the catch-all teardown branch). `Max_Retries`
(5) is never recorded either, because the branch that would write it is unreachable (§4.4's
correction). `Message_Header` (0), `Open_Message` (1), `Update_Message` (2) and `FSM` (4) are defined
but I found no send site for any of them. **VERIFIED** `[conn.c]` (every
`bgp_conn_notification_message_send` call site and every `conn_info_ptr->error_code =` assignment in
the file).

So in practice **OPNET's BGP sends exactly two NOTIFICATION error codes, 3 and 8, always with
subcode 0 and 19 octets of unwritten data.** That is a large simplification and it determines what an
acceptance test can assert.

---

## 8. Path attributes

### 8.1 What is modelled and what is not

`BgpT_Path_Attrs` is the complete set. **VERIFIED** `[bgp.h]`:

| RFC attribute | modelled? | field | notes |
|---|---|---|---|
| ORIGIN (1) | yes | `origin` : `BgpT_Path_Origin` | Igp=0, Egp=1, Incomplete=2; charged 4 octets on the wire (§2.7) |
| AS_PATH (2) | yes | `as_path_list_ptr` : list of `BgpT_Path_Segment`, plus a cached `as_path_length` | 2-octet AS numbers only |
| NEXT_HOP (3) | yes | `next_hop` : `InetT_Address` | 0.0.0.0 means "locally originated"; it is also how the attribute is suppressed |
| MULTI_EXIT_DISC (4) | yes | `multi_exit_disc` : `OpT_Int64` | −1 = unset |
| LOCAL_PREF (5) | yes | `local_pref` : `OpT_Int64` | −1 = unset |
| ATOMIC_AGGREGATE (6) | **no** | — | not present in any structure or packet field |
| AGGREGATOR (7) | **no** | — | not present |
| COMMUNITIES (8) | yes | `community_set_ptr` : `BgpT_Community_Set` | one array holds standard **and** extended communities |
| ORIGINATOR_ID (9) | yes | `originator_id` : `IpT_Address` | 0.0.0.0 = unset |
| CLUSTER_LIST (10) | yes | `cluster_list_ptr` : `List` of `IpT_Address` | |
| MP_REACH_NLRI (14) | yes | built at send time into `BgpT_Path_Attrs_In_Pkt` | VPNv4 and IPv6 only |
| MP_UNREACH_NLRI (15) | yes | same | |
| EXTENDED COMMUNITIES (16) | yes | shares `community_set_ptr` | tagged by the top two octets of the 64-bit value |

**ATOMIC_AGGREGATE and AGGREGATOR are absent because route aggregation is not implemented.** The
reference states that twice and acts on it: the AS-path parser throws away any AS_SET component it
finds in a route file, giving the lack of aggregation support as the reason, and the Adj-RIB-In
insert path records that a search for overlapping routes would have to be added before aggregation
could work. **VERIFIED** `[sup.c]` `bgp_support_as_path_parse`, `[conn.c]`
`bgp_conn_route_entry_process`.

`num_references` on `BgpT_Path_Attrs` is a reference count: one path-attribute block is shared by
every route entry that arrived in the same UPDATE, and the block is freed only when the count
reaches zero. `BgpT_Rte_Entry` carries its own `num_references` for the same reason (a route can sit
in Adj-RIB-In, the Loc-RIB and an Adj-RIB-Out at once). **VERIFIED** `[bgp.h]`,
`[sup.c]` (`bgp_support_rte_entry_insert` increments, `bgp_support_rte_entry_destroy` decrements).

### 8.2 AS_PATH representation

A `BgpT_Path_Segment` is `{segment_type, segment_length, segment_value_array}` where
`segment_length` is the **count of AS numbers**, not an octet count, and the array is ordered with
**the most recently prepended AS first**. **VERIFIED** `[bgp.h] [sup.c]`
(`bgp_support_local_as_add` writes the new AS at index 0 and shifts the rest up).

Segment ordering in the list, as the string builder documents and relies on: the list runs
`[AS set] [AS sequence] [Confed set] [Confed sequence]`, each optional, and a human-readable path is
produced by walking the list **backwards** and each segment **forwards**, which puts the nearest
neighbour leftmost and the origin rightmost. **VERIFIED** `[sup.c]`
`bgp_support_as_path_str_create`.

`bgp_support_local_as_add(attrs, as, seg_type)` — **VERIFIED** `[sup.c]`:

```
seg = last segment of attrs.as_path_list
if seg.segment_type != seg_type:
    seg = new empty segment of seg_type, appended to the list
prepend `as` at index 0 of seg.segment_value_array, shifting the rest
seg.segment_length += 1
if seg_type is As_Sequence or As_Set:
    attrs.as_path_length += 1          # confed segments do NOT count
```

So `as_path_length` deliberately excludes confederation segments — that is the "confederations are
invisible to path-length comparison" rule, and it is implemented by simply not counting them here.
**VERIFIED** `[sup.c]`, and the comment on `as_path_length` in `[bgp.h]` says the same.

`bgp_support_as_path_length_get(list, unique)` recomputes a length on demand.
**VERIFIED** `[sup.c]` line 6751:

```
length = 0
for each segment:
    if segment_type is As_Set or As_Confed_Set:
        length += 1                          # an unordered set counts as one hop
    elif unique:
        # collapse runs of the same AS, i.e. ignore AS-path prepending
        prev = -1
        for each as in segment:
            if as != prev: length += 1; prev = as
    else:
        length += segment.segment_length     # prepends counted
```

Note this function **does** count confed sequences, unlike the cached `as_path_length`. The two
numbers therefore differ for a confederation route, and the decision process uses the cached one.
**VERIFIED** `[sup.c]` (the function body; and §10 uses `path_attrs_ptr->as_path_length`).

### 8.3 Default path attributes for a locally originated route

`bgp_support_default_path_attrs_create(origin)` — **VERIFIED** `[sup.c]` line 1970:

| field | value |
|---|---|
| `origin` | the argument |
| `as_path_list_ptr` | one segment, type `As_Sequence`, `segment_length` = 0, value array NIL |
| `as_path_length` | 0 |
| `next_hop` | 0.0.0.0 |
| `local_pref` | **100 if `origin == Igp` (`BGPC_IGP_LOCAL_PREF`), otherwise 100 (`BGPC_DEFAULT_LOCAL_PREF`)** — both constants are 100, so the branch has no observable effect |
| `multi_exit_disc` | 0 (`BGPC_DEFAULT_MULTI_EXIT_DISC`) |
| `originator_id` | 0.0.0.0 |
| `cluster_list_ptr` | NIL |
| `community_set_ptr` | NIL |
| `num_references` | 1 (pre-charged so the shared default block is never freed) |

### 8.4 Unset sentinels and the import-time normalisation

LOCAL_PREF and MED are stored in **signed 64-bit** fields precisely so that −1 can mean "attribute
absent", which is what the size calculation needs. On receipt, the child normalises them before the
decision process ever sees them. **VERIFIED** `[bgp.h]` (the comment on the fields), `[conn.c]`
`bgp_conn_update_message_handle`:

```
if attrs.local_pref      == -1: attrs.local_pref      = 100   # BGPC_DEFAULT_LOCAL_PREF
if attrs.multi_exit_disc == -1: attrs.multi_exit_disc = 0     # BGPC_DEFAULT_MULTI_EXIT_DISC
...
if connection type is Ebgp:  attrs.local_pref = 100           # LOCAL_PREF never crosses an AS
```

Note the eBGP reset happens **after** the loop check and **after** the −1 normalisation, and it
overwrites whatever the peer sent — so a LOCAL_PREF received on an eBGP session is always discarded.
**VERIFIED** `[conn.c]`.

### 8.5 Communities

One array of 64-bit `BgpT_Community_Number` values holds both kinds. A value is "extended" when the
macro `IP_ACL_COMM_IS_EXT` says so, which is driven by the top two octets: an ordinary 32-bit
community is stored with 0xFFFF in the top two octets, an extended one is a genuine 64-bit value.
**VERIFIED** `[bgp.h]` (the comment on `BgpT_Community_Number`), `[sup.c]`
(`bgp_support_path_attr_size_bits_get` uses `IP_ACL_COMM_IS_EXT` to split the array).

The well-known values are the standard ones (§2.3). `BGPC_COMMUNITY_INTERNET` is 0.

Community helpers, all **VERIFIED** `[defs.h]` for signatures and `[sup.c]` for bodies as cited:

| function | what it does |
|---|---|
| `bgp_support_community_set(attrs, oper, value)` | apply one set/add/subtract operation for a single community |
| `bgp_support_community_list_array_set(attrs, oper, values)` | the same for a route-map value array |
| `bgp_support_community_acl_set(attrs, oper, acl)` | the same from an ACL-style community list |
| `bgp_support_communities_remove(attrs)` | delete the whole community set; returns whether anything changed |
| `bgp_support_specific_communities_remove(set, ext)` | delete only the standard (`ext=false`) or only the extended (`ext=true`) communities |
| `bgp_support_community_set_contains(set, value)` | membership test |
| `bgp_support_community_match(set, condition, list, any_comm)` | match a route's set against a configured community list |
| `bgp_support_communities_str_parse(group, str)` | parse a configured community string into a group |

### 8.6 Route-reflector attributes

- `bgp_support_local_cluster_id_add(attrs, &cluster_id)` puts our own cluster id at the front of
  CLUSTER_LIST, creating that list when none is present yet.
- `bgp_support_cluster_attrs_remove(attrs)` strips both ORIGINATOR_ID and CLUSTER_LIST. It is called
  on **every** route advertised to an eBGP peer, whether or not this router is a reflector, because
  this router might itself be a client.
- `bgp_support_cluster_id_find(list, id)` is the loop test.

**VERIFIED** `[defs.h]` (signatures), `[sup.c]` (`bgp_support_route_send_preprocess` call sites and
the comment explaining why the removal is unconditional).

### 8.7 Confederation path handling

- `bgp_support_confed_path_segments_remove(attrs)` strips every confederation segment from the AS
  path. It runs when a route leaves the confederation, i.e. on an `Ebgp` connection while
  `confed_id` is set, immediately before the confederation id is prepended as an `As_Sequence`.
- A route handed to a `Confed_Ebgp` peer gets the **local member AS** prepended as an
  `As_Confed_Sequence` instead, and LOCAL_PREF and MED are left alone.

**VERIFIED** `[sup.c]` `bgp_support_route_send_preprocess` (the two branches), `[defs.h]`.

### 8.8 AS override

`bgp_support_rte_entry_as_override(as_path_list, peer_as, my_as)` replaces **every** occurrence of
the peer's AS number in the path with the local AS number, and reports whether it changed anything.
It runs last, after the AS prepend, when `BGPC_CONN_FLAG_AS_OVERRIDE` is set on the connection — the
VPN case where two sites share one AS number. **VERIFIED** `[sup.c]`
`bgp_support_route_send_preprocess`, `[defs.h]` (`bgp_conn_as_override_is_enabled`).

---

## 9. Routing tables and route entries

### 9.1 Which tables exist

`BgpT_Rte_Table` with `table_type` ∈ {`RIB_In`, `RIB_Out`, `Loc_RIB`}. **VERIFIED** `[bgp.h]`.

| table | one per | created by | reached through |
|---|---|---|---|
| Adj-RIB-In | connection | the speaker | `conn.adj_rib_in_ptr` |
| Adj-RIB-Out | connection | the speaker | `conn.adj_rib_out_ptr` |
| Loc-RIB | node | the speaker (`bgp_adj_local_rib_ptr`) | `conn.adj_local_rib_ptr` on every connection (all peers share one pointer) |

`BgpT_Rte_Table` fields, **VERIFIED** `[bgp.h]`:

| field | meaning |
|---|---|
| `decision_proc_reqd` | set when the table changed and the decision process must run |
| `num_new_routes` | how many entries at the head of `new_routes_lptr` are fresh |
| `owner_as_number` | the local AS; used by the decision process for the eBGP/iBGP tie-break |
| `routeproc_id` | the IP unique route-process id for eBGP routes |
| `ibgp_routeproc_id` | the same for iBGP routes |
| `ibgp_admin` | administrative distance for iBGP routes |
| `rte_list_ptr` | the routes, **kept sorted by prefix** |
| `new_routes_lptr` | the temporary hand-off list to the parent |
| `table_type` | which of the three |
| `convergence_handle` | the convergence-statistics handle, only meaningful for the Loc-RIB |
| `bgp_per_prefix_distance_array_pptr` / `_size` | per-prefix administrative distances, parsed once from the IPv4 address-family attributes |

### 9.2 The route list is sorted and searched by binary search

`bgp_support_rte_entry_find(table, prefix, &pos)` does a binary search over `rte_list_ptr` using
`bgp_support_mp_prefix_compare`, and on a miss returns NIL with `pos` set to the insertion point. So
every table is a **prefix-sorted array**, and our port must preserve the same ordering to get
identical iteration order (which matters because the initial table dump walks the list backwards —
§7.4.1). **VERIFIED** `[sup.c]` `bgp_support_rte_entry_find`.

`bgp_support_ip_prefix_compare(a, b)` returns 0 when the two prefixes are identical, 1 when `a` is
more specific than `b`, 2 when `b` is more specific than `a`, and −1 when they do not overlap.
**VERIFIED** `[sup.c]`. Note the values 1 and 2 are *not* an ordering, so this function cannot be
used as a sort comparator; the sort uses `bgp_support_mp_prefix_compare`, which returns a signed
ordering. **VERIFIED** `[defs.h]` (two distinct functions), `[sup.c]`.

### 9.3 `BgpT_Rte_Entry`

**VERIFIED** `[bgp.h]`:

| field | type | meaning |
|---|---|---|
| `dest_prefix_ptr` | `BgpT_Mp_Prefix*` | the destination, carrying its address family |
| `path_attrs_ptr` | `BgpT_Path_Attrs*` | shared, reference-counted |
| `degree_of_preference` | `int` | the RFC's "degree of preference"; default `BGPC_DEFAULT_DEGREE_OF_PREF` = 100 |
| `weight` | `int` | Cisco-style weight, never advertised; locally originated routes get `BGPC_DEFAULT_LOCAL_RTE_WEIGHT` = 32768 |
| `local_adv_receive_peer_id` | `int` | which peer advertised it: ≥ 0 a real peer, −1 a `network`-statement route, −2 a redistributed route |
| `advertising_rtr_bgp_id` | `IpT_Address` | tie-break input |
| `advertising_rtr_as_number` | `int` | tie-break input |
| `advertising_neighbor_type` | `BgpT_Neighbor_Type` | None / Client / Non_Client — set only when this node is a reflector |
| `num_references` | `int` | how many tables hold it |
| `admin` | `int` | the administrative distance to use when installing into IP |

`advertising_neighbor_type` is set at import time: `Client` if this node is a reflector and the peer
carries `BGPC_CONN_AF_FLAG_RR_CLIENT`, `Non_Client` if this node is a reflector and the peer does
not, and `None` if this node is not a reflector at all. **VERIFIED** `[conn.c]`
`bgp_conn_reachability_info_process`.

### 9.4 Import path: from UPDATE to Adj-RIB-In

`bgp_conn_update_message_handle(pk)` — **VERIFIED** `[conn.c]`:

```
(withdrawn, nlri, attrs) = get_info_from_update(pk)   # splits plain fields and MP_*_NLRI

# STEP 1 — withdrawals
if withdrawn != none:
    drop from `withdrawn` any prefix that is one of this node's own interface addresses
    if withdrawn is now empty:
        free it;  conn.unreachable_rte_exists = false
    else:
        remove those prefixes from this peer's Adj-RIB-In
        conn.unreachable_rte_list = withdrawn
        conn.unreachable_rte_exists = true
else:
    conn.unreachable_rte_exists = false

# STEP 2 — reachability
if nlri != none:
    drop from `nlri` any prefix that is one of this node's own interface addresses
    if nlri is now empty: free it and the attrs; return
    if attrs.local_pref == -1:      attrs.local_pref = 100
    if attrs.multi_exit_disc == -1: attrs.multi_exit_disc = 0
    if update_loop_check(attrs):
        for each prefix in nlri: previously_advertised_route_check(prefix)
        free nlri and attrs
        return
    if connection type is Ebgp: attrs.local_pref = 100
    reachability_info_process(nlri, attrs)
    free nlri                 # NOT attrs: the Loc-RIB now references it
else:
    conn.adj_rib_in.num_new_routes = 0
```

Two behaviours worth calling out:

- **A peer advertising or withdrawing a host route for one of our own interface addresses is
  silently ignored**, in both directions, before anything else happens; the point is to stop a BGP
  route from shadowing a directly connected interface. **VERIFIED** `[conn.c]`
  `bgp_conn_remove_local_intf_updates`, read in full. Two details a port must copy:
  - the test for "host route" is `mask length == IPC_ADDR_STR_LEN`, and that macro is **32**. So
    the check catches an IPv4 /32 and **never catches an IPv6 /128**; what it does catch for IPv6
    is a /32, which is an ordinary aggregate. The function's own comment claims it covers /128 too.
    Treat this as a sixth comment-versus-code defect (§18.5) and reproduce the code.
  - at a Provider Edge the prefix is dropped only when the route and the interface are in the
    **same** routing instance: both non-VRF, or both in the same VRF. Otherwise the route is kept.
- **A route rejected by the loop check, or by an inbound policy, is treated as an implicit
  withdrawal if this peer had advertised it before.** `bgp_conn_previously_advertised_route_check`
  adds such prefixes to the withdrawal list. **VERIFIED** `[conn.c]`.

### 9.5 Loop check on import

`bgp_conn_update_loop_check(attrs)` — **VERIFIED** `[conn.c]` line 2124:

```
if BGPC_CONN_FLAG_ALLOW_AS_IN is set on this connection:
    return false                     # skip the whole check, AS-path part included
return  as_path_contains(attrs, my_as_number)
     or (my_confed_id != -1 and as_path_contains(attrs, my_confed_id))
     or (we are a reflector  and  attrs.originator_id == my_bgp_id)
     or (we are a reflector  and  attrs.cluster_list contains my cluster_id)
```

The containment test is `bgp_support_as_path_match(attrs, as, BgpC_Match_Condition_Contains)`.

Note that `allow-as-in` disables **all four** checks, not just the AS-path ones — including the
route-reflector originator-id and cluster-list checks. That is broader than the Cisco feature of the
same name. **VERIFIED** `[conn.c]` (the early return precedes everything).

### 9.6 Per-route import processing

`bgp_conn_reachability_info_process(nlri, attrs)` — **VERIFIED** `[conn.c]` line 1518:

```
conn.adj_rib_in.new_routes_lptr = new empty list
for each prefix in nlri:
    p   = copy of prefix
    rte = new route entry (p, attrs, peer_id = my_peer_id, weight = 0)
    af  = p.address_family_id
    if conn.af_info_array[af] is none:
        destroy rte; continue                      # address family not enabled on this peer
    rte.weight = conn.af_info_array[af].weight
    if not filter_policy_apply(rte, af.incoming_update_pib,
                               af.filter_opts.pre_filter_in, af.filter_opts.path_filter_in,
                               rte_received = true, conn_type = None):
        destroy rte
        previously_advertised_route_check(prefix)
        write 1 then 0 to the "BGP.Policy Discards" statistic
        continue
    rte.advertising_rtr_bgp_id    = conn.neighbor_bgp_id
    rte.advertising_rtr_as_number = conn.neighbor_as_number
    rte.advertising_neighbor_type = Client / Non_Client / None    (§9.3)
    route_entry_process(rte)
if conn.adj_rib_in.num_new_routes == 0: free the temporary list
```

The connection type is deliberately passed as `None` on the **inbound** call, so the policy engine
does not apply the well-known-community rules to a route being received. **VERIFIED** `[conn.c]`
(the comment on the call and the argument value).

`bgp_conn_route_entry_process(rte)` — **VERIFIED** `[conn.c]` line 1687:

```
if an entry for rte.dest_prefix already exists in Adj-RIB-In at position k:
    delete it
insert rte into Adj-RIB-In at position k
append a COPY of rte to Adj-RIB-In.new_routes_lptr
Adj-RIB-In.num_new_routes += 1
```

A **copy** goes on the hand-off list because the Loc-RIB entry and the Adj-RIB-In entry can differ:
at a VPN PE the Adj-RIB-In route from a CE is IPv4 while the Loc-RIB route is VPNv4.
**VERIFIED** `[conn.c]` (the comment on the copy).

### 9.7 Speaker-side installation into the Loc-RIB and into IP

`Update Message` (state 6) in the speaker, after invoking the child — **VERIFIED** `[bgp.c]`:

```
conn = connection for the ICI's conn_id
if conn is none: destroy the packet and return            # same tolerance as §6.5
update the "traffic received" statistics
invoke the child with the shared interrupt info
if conn.unreachable_rte_exists:
    list = conn.unreachable_rte_list
    (at a PE with a VRF peer, convert the prefixes IPv4 -> VPNv4 first)
    process_unfeasible_routes(list, conn.peer_id)
    conn.unreachable_rte_exists = false
else:
    list = none
if conn.adj_rib_in.num_new_routes > 0:
    for i in 0 .. num_new_routes-1:
        e = remove element i from conn.adj_rib_in.new_routes_lptr
        e.admin = (conn type is Ebgp) ? admin_distance : ibgp_admin_distance
        (at a PE with a VRF peer, stamp the route distinguisher)
        insert e at the HEAD of the speaker's new_rte_list
    reachability_info_process(conn)
    conn.adj_rib_in.num_new_routes = 0;  free the temporary list
n = size of the speaker's new_rte_list
if n > 0 or list != none:
    if this node is not an external-AS stub:
        propagate_new_routes(list, n, conn.peer_id)
    remove the first n entries from new_rte_list (do not free the entries)
    if list != none: destroy the withdrawal list
```

The `op_prg_list_remove(new_routes_lptr, count_i)` with an increasing index while elements are being
removed is worth noting: it removes element 0, then element 1 of what remains, and so on, so it
visits every **other** element of the original list if the list is longer than the counter expects.
In practice `num_new_routes` equals the list size and the loop drains it, but the indexing is
fragile. Our port should drain from the head. **VERIFIED** `[bgp.c]` (the loop as written).

`bgp_reachable_rte_process(rte, remote_vpn_site)` — **VERIFIED** `[bgp.c]` line 2714:

```
selected = route_select(ip_rte_table, Loc-RIB, rte, remote_vpn_site,
                        &old_rte, &old_pos, &nhlfe, &fec)
if not selected: return
append rte to the speaker's new_rte_list          # so it gets propagated onward
if old_rte is none:
    add = true;  update = delete = false
elif old_rte.admin != rte.admin or old_rte.next_hop != rte.next_hop:
    add = delete = true;  update = false          # IP cannot be edited in place
else:
    update = true;  add = delete = false          # metric-only change
bgp_update_ip_tables(old_rte, rte, ip_module_data, delete, update, add,
                     ibgp_proc_id, bgp_proc_id, ibgp_admin_distance, nhlfe, fec, Loc-RIB)
if old_rte is none: insert rte into the Loc-RIB at old_pos
else:               replace the Loc-RIB entry at old_pos with rte
```

**IP is updated before the BGP table**, and the add/delete/update decision is made purely on
(admin distance, next hop) equality. **VERIFIED** `[bgp.c]`.

`bgp_update_ip_tables` itself picks the route protocol each half of the operation is filed under
from the **administrative distance**, never from the advertising AS:

```
proto             = (old_rte.admin == ibgp_admin_distance) ? ibgp_proc_id : bgp_proc_id   # the delete
replacement_proto = (new_rte.admin == ibgp_admin_distance) ? ibgp_proc_id : bgp_proc_id   # the add/update
```

That is the same quantity the add/delete/update decision above is made on, which is what keeps the
two consistent: a replacement whose distance is unchanged is an in-place update of an entry that is
by construction under the same protocol, and a replacement whose distance changed is a delete under
the old protocol followed by an add under the new one. Reading the protocol off the advertising AS
instead would differ for a confederation-eBGP route -- which carries a member AS but the iBGP
distance (9.7, `absorb_new_routes`) -- and would leave IP holding two entries for one prefix.
**VERIFIED** `[sup.c]` `bgp_update_ip_tables`, read in full.

### 9.8 Convergence statistics triggers

Every Loc-RIB mutation fires `oms_routing_convergence_event_trigger(OmsC_Protocol_BGP, handle,
now, nil)`. There are **four** trigger sites:

| site | file | guard |
|---|---|---|
| `bgp_support_rte_entry_insert` | `[sup.c]` | `table_type == Loc_RIB` |
| `bgp_support_rte_entry_ith_place_insert` | `[sup.c]` | `table_type == Loc_RIB` |
| `bgp_support_ith_rte_entry_delete` | `[sup.c]` | `table_type == Loc_RIB` |
| the periodic scan, when a `network`-statement route's MED is updated to a changed IP cost | `[bgp.c]` | none — it names the Loc-RIB handle directly |

The first three check the table type, so Adj-RIB-In and Adj-RIB-Out changes never count.
`bgp_support_ith_rte_entry_replace` fires exactly one event, because it is implemented as
delete-then-raw-insert and only the delete triggers. **VERIFIED** `[sup.c] [bgp.c]` (all four
functions).

### 9.9 Next-hop reachability gate (synchronisation)

`bgp_support_route_select` rejects a route outright, before any comparison, if its NEXT_HOP is not
resolvable. **VERIFIED** `[sup.c]` line 1069:

```
if family != VPNv4 and next_hop != 0.0.0.0 and next_hop is not an IPv4-mapped address:
    if the IP common route table has no route to next_hop:
        return false                              # the route is unusable
if next_hop is an IPv4-mapped address:            # 6PE
    if no LSP to the remote PE: return false
elif remote_vpn_site:
    check for an LSP to the remote PE, but DO NOT reject if it is missing
    (the rejection is commented out, for VRF-lite support)
```

This is exactly what "synchronisation is always on" means in this model: a route is not usable
until its next hop is reachable by some other protocol. **VERIFIED** `[sup.c]`, and `[conn.c]`
(the commentary on `bgp_conn_local_tbl_advertise` states it outright).

### 9.10 Same-peer replacement shortcut

Also in `bgp_support_route_select`: if an entry for this prefix already exists **and it came from
the same peer** (`local_adv_receive_peer_id` matches), the new route replaces the old one
**without running the decision process at all**. **VERIFIED** `[sup.c]`.

This is correct behaviour (a peer's newer advertisement supersedes its older one) but it has a
consequence a test must check: a peer can make the local best route *worse* by re-advertising, and
no comparison against the previous value happens.

### 9.11 Withdrawal and replacement

`bgp_support_unreachable_routes_withdraw(table, withdrawn_list)` removes matching entries from a
table. **VERIFIED** `[defs.h] [sup.c]` line 1436.

`bgp_replacement_route_find(old_rte, ip_rte_table)` searches **every** connection's Adj-RIB-In for
the best alternative to a route that has just been withdrawn from the Loc-RIB, by running the
decision process pairwise over the candidates. **VERIFIED** `[bgp.c]` line 2792. Two things it
does **not** do, both of which matter: it does not skip the withdrawing peer's own Adj-RIB-In --
it does not have to, because the child removed the withdrawn prefixes from it before reporting
(§9.6) -- and it applies **no next-hop reachability gate**. The replacement path never calls
`bgp_support_route_select`, so §9.9's synchronisation gate gets no say here at all: whatever the
comparator picks is installed, resolvable next hop or not.

`bgp_unfeasible_routes_process` then installs it with the same three-way flag choice the import
path uses (§9.7), and the Loc-RIB follows the flags -- **VERIFIED** `[bgp.c]` line 2615:

| case | IP | Loc-RIB |
|---|---|---|
| no replacement | delete | `ith_rte_entry_delete(position)` |
| replacement, **same** `admin` | update (the next hop changes) | `ith_rte_entry_replace(position, new)` |
| replacement, **different** `admin` | delete, then add | `ith_rte_entry_delete`, then `ith_place_insert` at the same position |

The admin distance is what decides, because IP keys its entry by protocol id and the two BGP
distances are two different protocol ids (BGP and iBGP). An eBGP route replaced by another eBGP
route is therefore **one** update, not a withdrawal and an install.

<a name="s5-5a"></a>`bgp_support_mrai_delayed_rtes_purge(conn, withdrawn_list)` (§5.5a) does two
things per prefix, skipping a prefix whose address family this connection does not carry --
**VERIFIED** `[sup.c]` line 1319, read in full:

* if the MRAI hash **has** an entry for the prefix, any pending expiry event is cancelled and the
  held route is destroyed. The entry itself stays, with its `earliest_mrai_compliant_time`
  untouched: a withdrawal is never queued behind a delayed advertisement of the same prefix.
* if it has **no** entry, one is CREATED, with `earliest_mrai_compliant_time = now + MRAI +
  U(0, 0.001)` and no route. This is not incidental: a prefix this peer was never sent still
  starts an MRAI interval on this connection, so the first *later* advertisement of that prefix to
  that peer is delayed by a full interval instead of going out at once. The jitter is drawn only
  on this creating path.

`bgp_support_mrai_delayed_process(mrai_elem, 0)` is the per-route procedure callback the hold
above scheduled, with the element as its argument and `op_ev_state_ptr` set to the connection --
**VERIFIED** `[sup.c]` line 4102, read in full:

```
if conn.state != Established: return                 # the hold survives, deadline untouched
insert elem.rte_entry into conn.adj_rib_out          # find-replace-or-insert
conn.adj_rib_out.new_routes_lptr = a fresh one-element list holding it
conn.adj_rib_out.num_new_routes++
elem.rte_entry = none
elem.earliest_mrai_compliant_time = now + MRAI + U(0, 0.001)   # a FRESH interval
op_pro_invoke (conn.child, NIL)
```

The deadline reset on the way out is the part that is easy to miss: without it the entry's
deadline is left in the past, and the *next* advertisement of that prefix is judged compliant and
goes straight out, so one extra UPDATE escapes the rate limit.

`bgp_support_unreachable_routes_list_prune(conn, withdrawing_peer_id)` narrows ONE connection's
withdrawal list to the prefixes that peer actually has to be told about: a prefix survives only
when that connection's **Adj-RIB-Out** holds an entry for it *and* that entry's
`local_adv_receive_peer_id` is the withdrawing peer. Everything else -- a prefix the peer was never
sent, or one it was sent from a different peer -- is dropped from the list. A prefix that survives
also has its MRAI entry's `earliest_mrai_compliant_time` reset to `now + MRAI + U(0, 0.001)`, so
the next advertisement of that prefix to that peer is held for a full interval. **VERIFIED**
`[sup.c]` line 1476, read in full. *(Correction: this function was missing from the earlier draft
of this specification.)*

`bgp_unfeasible_routes_process(withdrawn_list, withdrawing_peer_id)` prunes the Loc-RIB and, for
each prefix that really was the best route, pulls in a replacement if one exists; afterwards the
list contains only the prefixes that were actually in the Loc-RIB, which is what gets advertised
onward as withdrawals. **VERIFIED** `[bgp.c]` line 2567, and `[bgp.c]` `Data Arrival` (the comment
describing exactly this post-condition).

---

### 9.12 Export path: the incremental advertisement

`bgp_conn_new_route_indication_handle()` is the child's side of "the Loc-RIB changed" and of
"an MRAI-delayed advertisement is now due". It is reached from `ESTABLISHED`'s exit executives
(§4.15) on a process interrupt from the parent, on a procedure interrupt with no argument memory,
and when another peer's TCP connection went down. **VERIFIED** `[conn.c]` line 1384, read in full:

```
if conn.unreachable_rte_exists:
    withdrawn = conn.unreachable_rte_list        # already removed from the Adj-RIB-Out by the parent
    conn.unreachable_rte_list = none
    conn.unreachable_rte_exists = false
else:
    withdrawn = none

if adj_rib_out.num_new_routes > 0:
    for i in 0 .. num_new_routes-1:
        rte   = remove the HEAD of adj_rib_out.new_routes_lptr
        nlri  = a new one-element list holding a copy of rte.dest_prefix
        attrs = a copy of rte.path_attrs      # each route is advertised on its own, because a
                                              # replacement route can carry different attributes
        if withdrawn != none or nlri != none:
            send_update(withdrawn, nlri, attrs)
            withdrawn = none                  # the withdrawals ride on the FIRST update only
    free adj_rib_out.new_routes_lptr
elif withdrawn != none:
    send_update(withdrawn, none, none)        # a withdrawal-only UPDATE, no path attributes
adj_rib_out.num_new_routes = 0
```

Three facts a reimplementation must reproduce, all **VERIFIED** `[conn.c]`:

1. **Withdrawals and an advertisement can share one UPDATE.** The withdrawal list is attached to the
   first UPDATE of the batch and then cleared, so the remaining UPDATEs of the same batch carry NLRI
   only. A batch of 3 new routes plus 2 withdrawals therefore produces **3** UPDATEs, the first of
   which carries both withdrawals.
2. **Each new route gets its own UPDATE and its own copy of the path attributes**, because a
   replacement route found after a withdrawal can have attributes that differ from its neighbours in
   the batch.
3. **A withdrawal-only UPDATE carries no path attributes at all** — both the NLRI list and the
   attribute block are passed as NIL, so `bgp_support_create_path_attrs_for_update` returns NIL and
   the size formula charges nothing for attributes (§7.4.2, test 11).

The routes in `new_routes_lptr` arrived there from the parent's `bgp_new_routes_propagate`, which
runs after the speaker's decision process (§9.7); the per-connection export pipeline of §11.2 is
applied on the way in, which is where MRAI can hold a route back.

`bgp_new_routes_propagate(unfeasible_list, num_new_routes, receive_peer_id)` -- **VERIFIED**
`[bgp.c]` line 2844, read in full:

```
for each conn in connection-list order:
    if conn.state != Established: continue
    if num_new_routes > 0:
        conn.adj_rib_out.new_routes_lptr = a fresh list
        for j in 0 .. num_new_routes-1:
            rte = new_rte_list[j]
            if conn.peer_id == rte.local_adv_receive_peer_id: continue   # PER ROUTE
            out = route_send_preprocess(conn, rte)                       # §11.2
            if out != none:
                conn.adj_rib_out.num_new_routes++;  append out
        if conn.adj_rib_out.num_new_routes == 0: free the list
    conn.unreachable_rte_list = a copy of unfeasible_list
    if unfeasible_list != none and conn.peer_id != receive_peer_id:
        (at a PE with a VRF peer, convert the prefixes VPNv4 -> IPv4 first)
        mrai_delayed_rtes_purge(conn, unfeasible_list)       # the WHOLE list, §5.5a
        unreachable_routes_list_prune(conn, receive_peer_id) # §9.11
        if conn.unreachable_rte_list is non-empty:
            unreachable_routes_withdraw(conn.adj_rib_out, conn.unreachable_rte_list)
            conn.unreachable_rte_exists = true
        else:
            conn.unreachable_rte_list = none
    if conn.unreachable_rte_exists or conn.adj_rib_out.num_new_routes > 0:
        op_pro_invoke(conn.child, NIL)                       # DIRECT, in this same event
        destroy conn.unreachable_rte_list
```

Two things a reimplementation must get right here, both **VERIFIED** `[bgp.c]`:

1. **The source-peer skip is per ROUTE, not per connection.** Every established connection is
   visited, the one the UPDATE arrived on included; only the individual routes that peer itself
   advertised are skipped. That is what lets a *replacement* route (§9.11) found in another peer's
   Adj-RIB-In be advertised back to the peer whose own route just went away -- a per-connection
   skip would swallow it. *(Correction: the earlier draft of §9.12 said the parent "walks every
   other connection", which is wrong.)*
2. **The child is invoked directly**, inside the interrupt that caused the propagation, not poked
   with a scheduled interrupt. The child therefore sees whatever the ambient interrupt is with no
   argument memory, which §4.15's exit executives route to
   `bgp_conn_new_route_indication_handle`, and the UPDATEs leave in the same event.

---

## 10. The best-path decision process

The whole decision process is the pairwise comparator `bgp_support_best_rte_find(a, b, my_as,
ip_cmn_rte_table, bgp_proc_id, ibgp_proc_id)`, which returns **1** if `a` is better and **2** if `b`
is better. It is never a sort; it is applied to exactly two candidates at a time, the incumbent
Loc-RIB entry and the newcomer. All **VERIFIED** `[sup.c]` line 1576, read in full.

### 10.1 The rules, in OPNET's exact evaluation order

| step | rule | comparison | wins |
|---|---|---|---|
| 0 | **Weight** | `a.weight` vs `b.weight` | higher |
| 1 | **Degree of preference** | `a.degree_of_preference` vs `b.degree_of_preference` | higher |
| 2 | **LOCAL_PREF** | `a.path_attrs.local_pref` vs `b.path_attrs.local_pref` | higher |
| 3 | **Locally originated** | NEXT_HOP == 0.0.0.0 | the one that is locally originated, if exactly one is |
| 4 | **AS-path length** | `a.path_attrs.as_path_length` vs `b.path_attrs.as_path_length` | shorter |
| 5 | **ORIGIN** | `a.path_attrs.origin` vs `b.path_attrs.origin` | lower ordinal, i.e. Igp(0) < Egp(1) < Incomplete(2) |
| 6 | **MED** | only if the first AS in each path is the same **and** the MEDs differ | lower |
| 7 | **eBGP over iBGP** | only if `advertising_rtr_as_number` differs between the two | the one whose advertiser type is `Ebgp` |
| 8 | **IGP metric to NEXT_HOP** | only if **both** advertisers are in the local AS and the two NEXT_HOPs differ and both metrics are finite and unequal | lower metric |
| 9 | **Advertising router ID** | `a.advertising_rtr_bgp_id` vs `b.advertising_rtr_bgp_id` as integers | lower |
| — | fall-through | two routers with the same BGP identifier | returns 1 (the incumbent `a`) |

Because the fall-through returns the **first** argument, the comparator is not antisymmetric:
`best(x, y)` and `best(y, x)` both answer "the first one" when x and y tie on all ten rules. Every
caller therefore has to pass the **incumbent first** and act only on an explicit 2. Both callers in
the reference do: `bgp_support_route_select` passes the Loc-RIB entry then the newcomer, and
`bgp_replacement_route_find` passes the best-so-far then the candidate. Pass them the other way
round and a tie evicts the incumbent, which churns the route, emits a convergence event and sends
an UPDATE the reference never sends.

`weight` is step 0 even though the function's own documentation block lists the rules starting at
"degree of preference". The code checks weight first. **VERIFIED** `[sup.c]` (the weight block
precedes the documented rule 1).

Note what is **not** in the list:
- No "prefer the oldest route" rule.
- No "prefer the route with the lowest neighbour address" final tie-break (the RFC's last resort);
  the last tie-break is the advertising router's BGP identifier, and after that the incumbent wins.
- No `always-compare-med`: the code says the feature is not supported.
- No deterministic-MED grouping.
- No "prefer the shortest cluster list".

### 10.2 Step 3 — "locally originated" is detected by NEXT_HOP == 0.0.0.0

```
if a.next_hop == 0.0.0.0 and b.next_hop != 0.0.0.0: return 1
if b.next_hop == 0.0.0.0 and a.next_hop != 0.0.0.0: return 2
# if both or neither are local, fall through
```

`InetI_Default_v4_Addr` is the 0.0.0.0 constant. **VERIFIED** `[sup.c]`.

### 10.3 Step 6 — MED is compared only within one AS

```
first_as(attrs):
    seg = head segment of attrs.as_path_list
    return 0 (BGPC_DEFAULT_AS_NUMBER) if seg.segment_length == 0
           else seg.segment_value_array[0]

if first_as(a) == first_as(b) and a.multi_exit_disc != b.multi_exit_disc:
    return (a.multi_exit_disc < b.multi_exit_disc) ? 1 : 2
```

**VERIFIED** `[sup.c]` `bgp_support_first_as_in_path_get`.

Three consequences, the third of which is easy to miss:
- `first_as` reads the **head** segment of the list and nothing else. By the ordering of §8.2 that
  is the AS_SET segment if one exists, otherwise the AS_SEQUENCE segment; since the model never
  builds an AS_SET (§10.4) it is always the AS_SEQUENCE segment. For a path that came from outside
  the local AS, that segment's element 0 is the most recently prepended AS, which is what "the AS
  that advertised this to us" means.
- Two locally originated routes both report first AS = 0, so their MEDs **are** compared against
  each other.
- **Every route originated inside a confederation also reports first AS = 0**, no matter which
  member AS advertised it. A confederation prepend goes into a *second*, `As_Confed_Sequence`
  segment (§10.4), leaving the head `As_Sequence` at the length 0 it was created with, and
  `first_as` on an empty segment returns `BGPC_DEFAULT_AS_NUMBER` = 0. Combined with §11.5 — MED is
  not reset on a `Confed_Ebgp` advertisement — this means **MEDs are compared across member ASes
  inside a confederation**, which is the opposite of what step 6's "only within one AS" guard looks
  like it is doing. Routes that entered the confederation from a true eBGP peer are unaffected,
  because their head segment is non-empty. **VERIFIED** `[sup.c]`
  (`bgp_support_first_as_in_path_get`, `bgp_support_local_as_add`,
  `bgp_support_default_path_attrs_create`, and the `Confed_Ebgp` branch of
  `bgp_support_route_send_preprocess`).

### 10.4 Step 7 — advertiser type classification

```
neighbor_type(rte, my_as):
    if rte.advertising_rtr_as_number == my_as:                return Ibgp
    if size(rte.path_attrs.as_path_list) > 1:                 return Confed_Ebgp
    return Ebgp

if a.advertising_rtr_as_number != b.advertising_rtr_as_number:
    ta = neighbor_type(a, my_as);  tb = neighbor_type(b, my_as)
    if ta == Ebgp and tb != Ebgp: return 1
    if tb == Ebgp and ta != Ebgp: return 2
```

**VERIFIED** `[sup.c]` `bgp_support_neighbor_type_determine`.

Two things a 1:1 port must know:
- Confederation-external peers are deliberately lumped with iBGP for this rule, so a true eBGP path
  beats a confed-eBGP path.
- The classification is "the AS-path list has more than one segment ⇒ confederation peer". The
  function's own comment describes it as a search for a confed-sequence segment, which is not what
  the code does — but for every path OPNET itself can build the two agree, and the reason is worth
  stating because it is not obvious. `bgp_support_default_path_attrs_create` always starts a path
  with one `As_Sequence` segment, `bgp_support_local_as_add` only ever *appends* a segment of a new
  type at the tail, and the only type it is ever asked for besides `As_Sequence` is
  `As_Confed_Sequence` (export step 11). So a second segment appears **exactly** when a
  confederation prepend has happened, and never otherwise: `bgp_support_as_path_parse` builds
  exactly one segment from a route file (it discards the AS_SET part, §14.3) and nothing in the
  model creates an AS_SET. The "misclassification" of an AS_SET + AS_SEQUENCE path is therefore
  **unreachable** in this model, not merely unlikely. **VERIFIED** `[sup.c]`
  (`bgp_support_default_path_attrs_create`, `bgp_support_local_as_add`,
  `bgp_support_as_path_parse`, and every `bgp_support_local_as_add` call site).
- The rule is guarded by `advertising_rtr_as_number` differing, so two eBGP routes from the same
  neighbouring AS skip it.

### 10.5 Step 8 — IGP metric to the next hop

```
if a.advertising_rtr_as_number == my_as and b.advertising_rtr_as_number == my_as
   and a.next_hop != b.next_hop:
    d1 = igp_metric_to_next_hop(a)
    if d1 != INFINITY: d2 = igp_metric_to_next_hop(b)
    if d1 != INFINITY and d2 != INFINITY and d1 != d2:
        return (d1 < d2) ? 1 : 2
```

So the IGP-metric rule applies **only when both routes came from iBGP peers**. An eBGP-vs-eBGP or
mixed pair never reaches it.

`igp_metric_to_next_hop(rte)` — **VERIFIED** `[sup.c]`
`bgp_support_igp_metric_to_next_hop_get`:

```
metric = INFINITY
look up rte.path_attrs.next_hop in the IP common route table
if found:
    if the entry's source protocol is "not BGP":
        metric = the entry's least cost
    else:
        # the next hop is itself reached by a BGP route; recurse one level
        look up that entry's first hop
        if found and its source protocol is "not BGP":
            metric = that entry's least cost
        # a second level of BGP indirection leaves the metric at INFINITY
return metric
```

**The "not BGP" test is written with a logical OR**: `bgp_proc_id != src || ibgp_proc_id != src`.
Since `bgp_proc_id` and `ibgp_proc_id` are different values, at least one of the two inequalities
holds for any `src`, so the condition is **always true** and the else-branch (the recursion) is dead
code. The practical effect: step 8 always uses the least cost of whatever IP route covers the next
hop, even when that route is itself a BGP route. This is a defect in OPNET, **VERIFIED** by reading
the two `if` conditions in `bgp_support_igp_metric_to_next_hop_get`. Our implementation should
reproduce it behind the same compatibility flag as the size defects of §7.4.2 and compute the
intended `&&` by default.

`d2` is only assigned when `d1` is finite, and the guard that reads `d2` tests `d1 != INFINITY`
first; C's left-to-right `&&` short-circuit makes this safe but it is fragile, and in our port `d2`
should simply be initialised to infinity.

### 10.6 When the decision process runs

**VERIFIED** `[sup.c] [bgp.c]`:

1. Per newly accepted route, from `bgp_reachable_rte_process` → `bgp_support_route_select` →
   `bgp_support_best_rte_find`, but **skipped** when the incumbent came from the same peer (§9.10).
2. When a route is withdrawn and a replacement must be chosen, from `bgp_replacement_route_find`,
   which runs the comparator pairwise across all peers' Adj-RIB-In entries. **VERIFIED** `[bgp.c]`.

It is **not** run on a timer, and there is no "scan for better paths" sweep other than the periodic
scan described in §12.4, which is about reachability and NLRI metric changes, not about re-running
the comparator.

### 10.7 Full pseudocode

```
best_of(a, b, my_as, ip_table, bgp_proc_id, ibgp_proc_id) -> 1 or 2:
    if a.weight               != b.weight:               return a.weight > b.weight ? 1 : 2
    if a.degree_of_preference != b.degree_of_preference:  return a.degree_of_preference > b.degree_of_preference ? 1 : 2
    pa = a.path_attrs;  pb = b.path_attrs
    if pa.local_pref != pb.local_pref:                    return pa.local_pref > pb.local_pref ? 1 : 2
    a_local = (pa.next_hop == 0.0.0.0);  b_local = (pb.next_hop == 0.0.0.0)
    if a_local and not b_local: return 1
    if b_local and not a_local: return 2
    if pa.as_path_length != pb.as_path_length:            return pa.as_path_length < pb.as_path_length ? 1 : 2
    if pa.origin != pb.origin:                            return pa.origin < pb.origin ? 1 : 2
    if first_as(pa) == first_as(pb) and pa.multi_exit_disc != pb.multi_exit_disc:
                                                          return pa.multi_exit_disc < pb.multi_exit_disc ? 1 : 2
    if a.advertising_rtr_as_number != b.advertising_rtr_as_number:
        ta = neighbor_type(a, my_as);  tb = neighbor_type(b, my_as)
        if ta == Ebgp and tb != Ebgp: return 1
        if tb == Ebgp and ta != Ebgp: return 2
    if a.advertising_rtr_as_number == my_as and b.advertising_rtr_as_number == my_as
       and pa.next_hop != pb.next_hop:
        d1 = igp_metric(a);  d2 = INFINITY
        if d1 != INFINITY: d2 = igp_metric(b)
        if d1 != INFINITY and d2 != INFINITY and d1 != d2: return d1 < d2 ? 1 : 2
    if a.advertising_rtr_bgp_id != b.advertising_rtr_bgp_id:
        return a.advertising_rtr_bgp_id < b.advertising_rtr_bgp_id ? 1 : 2
    return 1
```

This comparator is **not** a strict weak ordering (step 7 and step 8 are conditional on the pair),
so it must be used exactly as OPNET uses it — pairwise against the incumbent — and never handed to a
sort algorithm. Our implementation should assert that.

---

## 11. iBGP vs eBGP, next-hop-self, route reflection, confederations, peer groups

### 11.1 Deciding the connection type

`bgp_connection_type_set()` — **VERIFIED** `[conn.c]` line 1790:

```
if conn.neighbor_as_number == my_as_number:        conn.type = Ibgp
elif is_confed_peer(conn.neighbor_as_number, my_confed_id, confed_peer_list):
                                                   conn.type = Confed_Ebgp
else:                                              conn.type = Ebgp
```

`is_confed_peer(remote_as, confed_id, list)` returns false immediately if `confed_id` is
`BGPC_INVALID_CONFED_ID` (−1); otherwise it is a linear search of the configured member-AS array.
**VERIFIED** `[sup.c]` line 2485.

The type is computed at configuration time and **recomputed** when a peer's AS number is learned
from its OPEN (§4.11). **VERIFIED** `[conn.c]`.

### 11.2 Export rules — the complete `bgp_support_route_send_preprocess` order

This one function is the entire export pipeline. It returns the route to advertise, or NIL to
suppress it. All **VERIFIED** `[sup.c]` line 3692, read in full. The steps run in exactly this order:

1. **VRF import check** (BGP/MPLS VPN only). If the peer is a VRF site: a non-VPNv4 prefix is
   suppressed; otherwise, if the VRF has any policies at all and the VRF's import policy rejects the
   route, suppress it. If the VRF has neither import nor export policies (VRF-lite), advertise.
2. **iBGP-to-iBGP suppression.** When the advertising peer sat in the local AS **and** this
   connection is `Ibgp`:
   - this router is no reflector → **suppress**;
   - if the route came from a `Non_Client` and this peer is **not** a client → **suppress**;
   - if the route came from a `Client` and this peer **is** a client and client-to-client reflection
     is **off** → **suppress**;
   - otherwise mark the route as a **reflected route** and continue.
3. **Copy the route entry**, so nothing below mutates the Loc-RIB.
4. **VPNv4 → IPv4 conversion** if the peer is a CE.
5. **Address-family gate.** If the (possibly converted) family is not enabled on this peer, suppress.
6. **MED reset on eBGP.** If the connection is `Ebgp` **and** the route came from a real peer
   (`local_adv_receive_peer_id >= 0`, i.e. not a `network` or redistributed route), set
   `multi_exit_disc = -1` (unset). Done **before** policies, so an outbound route map can set a MED.
7. **Route-reflector attributes**, only for a reflected route:
   - to a **non-client**: set ORIGINATOR_ID to this router's BGP identifier if it is still 0.0.0.0,
     **and** prepend the local cluster id to CLUSTER_LIST;
   - to a **client**: set ORIGINATOR_ID only, no cluster-list change.
8. **NEXT_HOP rewrite.** Set NEXT_HOP to `conn.update_source_addr` when **any** of:
   - next-hop-self is enabled for this peer/family, or the family is VPNv4 — **and** this is not a
     reflected route; or
   - the route is a `network`-statement route (peer id −1); or
   - the route is a redistributed route (peer id −2); or
   - the connection type is `Ebgp`.

   For an IPv6 destination with an IPv4 update source, the address is converted to
   `::FFFF:a.b.c.d` (an IPv4-**mapped** address) if MPLS is enabled on the node — the 6PE case — and
   to `::a.b.c.d` (an IPv4-**compatible** address) otherwise.
9. **Outbound policy.** Run `bgp_support_rte_filter_policy_apply` with this family's
   `outgoing_update_pib`, `pre_filter_out` and `path_filter_out`, with `rte_received = false` and the
   real connection type. If it rejects, destroy the copy, **write 1 then 0 to
   `BGP.Policy Discards`**, and suppress.
10. **Community stripping**, skipped entirely for a reflected route. Pick the ibgp or ebgp pair of
    flags according to the connection type, then:
    - neither send-community nor send-extcommunity → remove the whole community set;
    - send-extcommunity only → remove the standard communities;
    - send-community only → remove the extended communities.
11. **AS-path and LOCAL_PREF, by connection type:**
    - `Ebgp`: set `local_pref = -1` (unset — LOCAL_PREF must not leave the AS); strip ORIGINATOR_ID
      and CLUSTER_LIST unconditionally; then, if **not** in a confederation, prepend the local AS as
      an `As_Sequence`; if in a confederation, first remove every confederation segment and then
      prepend the **confederation id** as an `As_Sequence`.
    - `Confed_Ebgp`: prepend the local **member** AS as an `As_Confed_Sequence`. LOCAL_PREF and MED
      are left untouched.
    - `Ibgp`: nothing — no prepend, LOCAL_PREF and MED pass through.
12. **AS override**, if the flag is set: replace every occurrence of the peer's AS in the path with
    the local AS.
13. If nothing in steps 4–12 actually changed the route, throw the copy away and reuse the original
    entry (with its reference count bumped).
14. **MRAI check.** If compliant, insert the route into this peer's Adj-RIB-Out and return it. If
    not, return NIL — deliberately, so the caller does not count a new Adj-RIB-Out route; the route
    will reach the Adj-RIB-Out when the MRAI event fires.

### 11.3 Next-hop-self

Controlled by `BGPC_CONN_AF_FLAG_NHS` per connection per family, tested with
`bgp_conn_nhs_is_enabled(conn, family)`. **VERIFIED** `[bgp.h] [defs.h]`.

The flag is set in exactly one place, when the connection's per-family record is built, and the
resolution has only two levels -- the **router-level** `Next Hop Self` attribute is never read at
all:

```
resolved = per-neighbour-per-family "Next Hop Self"        # -1 "Not Configured" means unresolved
if resolved:
    if next_hop_self != 0: flags |= BGPC_CONN_AF_FLAG_NHS   # ANY non-zero value, see below
else if the neighbour-level attribute exists:
    if next_hop_self == 1: flags |= BGPC_CONN_AF_FLAG_NHS   # only the exact "Enabled"
```

The attribute's symbol map is `Not Configured` = −1 (per family / per neighbour only), `Disabled` =
0, `Enabled` = 1, `Disable Inherited` = 2, with the per-family and per-neighbour default
`Not Configured` and the router-level default `Disabled`. Two things follow, both recorded in
§18.5: the per-family test is "non-zero", so **`Disable Inherited` turns next-hop-self ON**, and the
reference carries an admission next to it that the symbol is not handled; and the three macros
`BGPC_NEXT_HOP_SELF_DEFAULT` (0), `_ENABLED` (1), `_DISABLED` (2) that the header defines are **dead
code** whose names do not line up with that map -- its 2 is `Disable Inherited`, not `Disabled`.
**VERIFIED** `[bgp.c]` (the only two `next_hop_self` reads in the model) and the attribute records
of `[bgp.m]` (router level and address-family level, symbol values decoded).

The effective rule, from step 8 above: **the NEXT_HOP is always rewritten on an eBGP session, always
rewritten for locally originated routes, and rewritten on an iBGP session only if next-hop-self is
on (or the family is VPNv4) and the route is not being reflected.** Reflected routes keep their
NEXT_HOP even when next-hop-self is configured — that is the RFC 4456 rule and it is implemented by
the `&& (!reflected_route)` guard. **VERIFIED** `[sup.c]`.

### 11.4 Route reflection

| aspect | how it works |
|---|---|
| is this node a reflector? | `local_info.rr_info_ptr != NIL`, i.e. a cluster id was configured. Macro `bgp_node_is_route_reflector`. |
| cluster id | `BgpT_Route_Reflector_Info.cluster_id`, one `IpT_Address` per node — **one cluster per router**, not per peer group |
| is this peer a client? | `BGPC_CONN_AF_FLAG_RR_CLIENT`, per family. Macro `bgp_conn_nbr_is_rrc`. |
| client-to-client reflection | `BGPC_CONN_AF_FLAG_CLI_TO_CLI_REFL`, per family. Macro `bgp_conn_nbr_cli_to_cli_ref_enabled`. |
| where the client/non-client label is stored per route | `BgpT_Rte_Entry.advertising_neighbor_type`, stamped at import (§9.3) |
| ORIGINATOR_ID | set to this router's BGP identifier on reflection **only if still 0.0.0.0**, so the first reflector owns it |
| CLUSTER_LIST | the local cluster id is prepended only when reflecting **to a non-client** |
| loop prevention | on import, a route whose ORIGINATOR_ID equals our BGP identifier, or whose CLUSTER_LIST contains our cluster id, is dropped — but only when this node is a reflector (§9.5) |
| policies on reflection | **not applied.** Step 7 of §11.2 is reached before step 9, but the model's comment cites RFC 2796 §8 and the flow still runs step 9 for reflected routes — see the note below |

**VERIFIED** `[bgp.h] [defs.h] [sup.c] [conn.c]` as cited above.

Note on policies and reflection: the comment above step 7 says that for a reflected route the
policies are not applied and only ORIGINATOR_ID and CLUSTER_LIST are adjusted, but the code does
**not** skip step 9 — the outbound filter/route-map call is unconditional. What the
`reflected_route` flag actually skips is step 10 (community stripping) and the eBGP/confed AS-path
handling of step 11 does not apply because a reflected route by definition goes to an `Ibgp` peer.
So the comment overstates what is skipped. **VERIFIED** `[sup.c]` (the call to
`bgp_support_rte_filter_policy_apply` has no `reflected_route` guard).

There is a log message `bgp_client_list_empty_log_write` for a reflector configured with no clients.
**VERIFIED** `[log.h]`.

### 11.5 Confederations

| aspect | how it works |
|---|---|
| configured by | a confederation identifier plus a list of member AS numbers (`BgpT_Confed_Peer_List`) |
| not in a confederation | `confed_id == BGPC_INVALID_CONFED_ID` (−1) |
| peer classification | a peer whose AS is in the member list, and is not our own AS, is `Confed_Ebgp` |
| AS number advertised in OPEN | the **confederation id** to a true `Ebgp` peer; the **member AS** otherwise (§7.3) |
| AS path, leaving the confederation | confederation segments removed, then the confederation id prepended as `As_Sequence` |
| AS path, within the confederation | the member AS prepended as `As_Confed_Sequence` |
| AS-path length | confederation segments do **not** increment the cached `as_path_length` (§8.2) |
| LOCAL_PREF across member ASes | preserved (the `Confed_Ebgp` branch does not reset it) |
| MED across member ASes | preserved — **and compared**, because every confederation-internal route reports first AS = 0 to decision step 6 (§10.3) |
| loop check | the confederation id is also searched for in the AS path on import (§9.5) |
| decision process | a `Confed_Ebgp` advertiser counts as iBGP for step 7 (§10.4) |
| deferred OPEN | if the peer AS is unknown and we are in a confederation, the OPEN is withheld until the peer's OPEN reveals its AS (§4.10) |

**VERIFIED** `[conn.c] [sup.c] [bgp.h]` as cited in §4.10, §4.11, §8.7, §10.4, §11.1, §11.2.

### 11.6 Peer groups

**There is no peer-group object in this model.** A repository-wide grep of the five BGP source files
for "peer group", "peer_group" and "peergroup" returns nothing. What exists instead is:

- **attribute inheritance** from a neighbour-level group for IOS-XR-style nodes, via
  `bgp_nbr_session_attribute_get(nbr_objid, "<group>", "<attribute>", …)` — and the model explicitly
  states that non-XR devices inherit nothing from a group;
- **policy copying** between two connection records, `bgp_neighbor_policy_info_copy(from, to)`, used
  when an inbound connection adopts a configured neighbour's settings (§3.6) and during collision
  resolution (§3.5).

So a reimplementation gets peer-group semantics by expanding the group at configuration time into
per-neighbour settings. **VERIFIED** `[bgp.c]` (the inheritance comment in the MRAI parsing block,
`bgp_neighbor_policy_info_copy`), and the grep result.

---

## 12. Loop prevention, synchronisation, aggregation

### 12.1 Loop prevention — the complete set of mechanisms

| mechanism | where | effect |
|---|---|---|
| AS-path contains the local AS | import, `bgp_conn_update_loop_check` | the whole UPDATE's NLRI is discarded |
| AS-path contains the confederation id | import, same function, only when `confed_id != -1` | same |
| ORIGINATOR_ID equals our BGP identifier | import, same function, only when this node is a reflector | same |
| CLUSTER_LIST contains our cluster id | import, same function, only when this node is a reflector | same |
| iBGP routes are not re-advertised to iBGP peers | export, step 2 of §11.2 | suppressed unless this node is a reflector |
| route-reflector client/non-client rules | export, step 2 of §11.2 | suppressed per RFC 4456 |
| `allow-as-in` | import | disables **all four** import checks |
| `as-override` | export, step 12 | rewrites the peer's AS out of the path, deliberately defeating the peer's own AS-path check |

**VERIFIED** `[conn.c] [sup.c]` as cited in §9.5 and §11.2.

A route rejected by the loop check is also treated as an implicit withdrawal of anything that peer
had previously advertised for the same prefixes (§9.4). **VERIFIED** `[conn.c]`.

`bgp_support_as_path_match(attrs, as, condition)` is the AS-path search used by both the loop check
and the policy engine. **VERIFIED** `[sup.c]` line 2322:

```
for each segment in attrs.as_path_list:
    if condition is Equals or StartsWith:
        if segment is empty: return false
        return segment.value[0] == as                     # returns on the FIRST segment
    if condition is EndsWith:
        if segment is empty: return false
        return segment.value[segment_length - 1] == as     # returns on the FIRST segment
    if condition is Contains:
        scan the whole segment; return true on a hit
return false
```

Note that for `Equals`, `StartsWith` and `EndsWith` the function **returns from inside the first
iteration** — it only ever examines the first segment of the path and never continues to later
segments. Only `Contains` iterates over all segments. A reimplementation must copy this, because it
changes which routes a `StartsWith`/`EndsWith` AS-path filter matches on a confederation path.
**VERIFIED** `[sup.c]` (both `FRET` statements sit inside the segment loop).

Also note `Equals` and `StartsWith` are treated identically: there is no check that the path has
length one.

### 12.2 Synchronisation

**Synchronisation is always on and cannot be turned off.** There is no `no synchronization`
attribute; the model states outright that synchronisation is permanently on. The enforcement is the
next-hop reachability gate of §9.9: `bgp_support_route_select` rejects any route whose NEXT_HOP is
not resolvable in the IP common route table, and because the gate runs before the comparator, such a
route never enters the Loc-RIB at all. **VERIFIED** `[conn.c]`
(`bgp_conn_local_tbl_advertise` comment), `[sup.c]` (`bgp_support_route_select`), and a grep of the
BGP sources for "synchroniz"/"synchronis" returns exactly that one comment.

The consequence the model works around: on the initial table dump the Loc-RIB is walked **backwards**
so that directly connected BGP networks go out before routes whose NEXT_HOP lies inside them (§7.4.1).
Our implementation must reproduce the same ordering or the receiver will reject routes it would
otherwise accept, and the UPDATE counts in a test will not match.

### 12.3 Aggregation

**Not implemented.** There is no `aggregate-address` attribute, no AS_SET creation, no
ATOMIC_AGGREGATE and no AGGREGATOR attribute (§8.1). The three traces of the intent are:

- the AS-path parser for external-AS route files **discards** any AS_SET component, and notes that aggregation is unsupported;
- `bgp_conn_route_entry_process` has a note that an overlapping-prefix search would have to be added
  when aggregation support arrives;
- `bgp_support_as_path_length_get` and `bgp_support_as_path_str_create` both handle AS_SET and
  AS_CONFED_SET segments correctly (a set counts as one hop), so the *reading* side is ready even
  though nothing in the model produces a set.

**VERIFIED** `[sup.c]` (lines 667, 6765, 7063), `[conn.c]` (line 1701), and the grep of §8.1.

For our port: implement the set-aware path-length and string functions (they are cheap and they make
externally supplied paths work), and leave aggregation out of the first version so the OPNET
comparison runs match. Record it as a known gap in the module doc.

### 12.4 The periodic scan

A node-level periodic scan exists and is scheduled from `Create_Connection`. **VERIFIED**
`[bgp.c]`:

```
if not bgp_sim_efficiency_enabled:
    schedule a procedure call at now + scan_period with code BGPC_SCAN_NEIGHBOR_DOWN
    to bgp_support_periodic_scan
```

It **reschedules itself every period unconditionally**, but it only does any work when the FIB has
changed recently: the whole body is guarded by `ip_rte_table.last_update_time >= now - scan_period`,
so a quiet network costs one comparison per period. **VERIFIED** `[bgp.c]`
`bgp_support_periodic_scan`.

Its two jobs, from the model's own description: detect that a previously unreachable neighbour has
become reachable again, and detect metric changes on `network`-statement (NLRI) routes. When it finds
a neighbour reachable it invokes that neighbour's child **directly**, inside its own procedure
interrupt, so the child's `op_intrpt_code()` is still `BGPC_SCAN_NEIGHBOR_DOWN` and it reads the
event as `SCAN_FOUND_NEIGHBOR_UP_AGAIN` and therefore as `RECOVERY`, taking it out of `IDLE` into
`CONNECT` (§4.1, §4.2). **VERIFIED** `[bgp.c]` (`bgp_support_periodic_scan`, read in full),
`[conn.c]` (the two macros).

**Correction (`bgp` module, from reading `bgp_support_periodic_scan` in full):** the body is more
specific than the original draft said, and two of the extra conditions are protocol-visible.

```
if ip_rte_table.last_update_time >= now - scan_period:
    # 1. the metric part, FIRST
    collect the network-statement routes whose Loc-RIB metric changed into new_rte_list
    n = size of new_rte_list
    propagate_new_routes(none, n, BGPC_REDIST_ROUTE_PEER_ID)   # peer id -2, not "none"
    drain n entries from the head of new_rte_list
    # 2. the neighbour part
    for each connection, in connection-list order:
        if conn.state == Idle
           and conn.neighbor_ip_address is in the IP route table
           and failure_time == 0.0:                 # i.e. NOT in the Node failure state
            if conn.locally_initiated:              # only the initiating side re-connects
                op_pro_invoke(conn.child, nil)
reschedule self after another scan_period           # unconditionally
```

The two conditions worth spelling out, because they decide whether a session ever comes back:

- **a neighbour is re-connected only from the initiating side**, which the reference states as the
  reason for the test. A connection whose `locally_initiated` is false is skipped for ever.
- **nothing is revived while the node is in `Node failure`**: the recovery interrupt does not by
  itself put the speaker back into `Active`, so a scan that ran in between would re-open sessions
  the node cannot yet serve.

Together with §3.7 (the collision loser is reaped) that has a consequence a port should know about:
after a connection collision each end is left holding only the record the *peer* opened, and neither
the Restart timer (armed only when `locally_initiated`, §4.4) nor the scan will re-open such a
record. What rescues it is `bgp_node_recovery_handle` (§3.8), which marks every `Idle` connection
`locally_initiated` on the way out of `Node failure` -- so the rule to carry over is that a
peer-initiated record is skipped by the Restart timer and the scan *until a node recovery turns it
into a locally initiated one*.

The metric part propagates with `BGPC_REDIST_ROUTE_PEER_ID` (−2): the scan feeds its routes in
exactly as redistribution does, on the grounds that it is a narrower case of the same thing.

The early-out is `ip_rte_table_ptr->last_update_time >= op_sim_time() - scan_period`, and it guards
**both** halves of the body, the metric collection and the neighbour revival. A port must feed it
the real quantity: with it hard-wired to "changed" a quiet network re-reads every `network` route's
IGP metric every period and keeps reviving Idle sessions, which is protocol-visible -- a session
that fell to `IDLE` on a hold-timer expiry, with the link and the route table untouched, is revived
on the very next pass instead of waiting for a period in which IP's table actually changed. A node
with no route table at all has no such time to compare, and the body runs.

The scan period comes from a per-node attribute; `BGPC_TIMER_SCAN_NOT_USED` = −1 is the "Not Used"
symbol-map value. The scan is disabled entirely in simulation-efficiency mode. **VERIFIED**
`[bgp.c]`.

The speaker also keeps `nlri_routes_lptr`, a list of the `network`-statement routes, specifically so
the scan can watch their metrics. **VERIFIED** `[bgp.c]` `bgp_sv_init`.

### 12.5 Fast external fallover

When IP's observer reports a link state change, the speaker's `Active` state takes the
`FAST_EXTERNAL_FALLOVER` transition and runs `bgp_fast_fail_notify(intrpt_code)`.
**VERIFIED** `[bgp.c]`, read in full:

```
if intrpt_code != IPC_INTRPT_TYPE_LINK_FAIL: return     # recovery notifications are ignored
client = op_intrpt_state_ptr_get()                      # the IP observer's client record
conn    = client.client_sptr                            # the ONE connection this observer watches
if conn.state == Established:
    op_pro_invoke(client.client_phandle, nil)
```

Three mechanics a port must copy, because they are easy to get wrong:

- It does **not** schedule a new interrupt. It calls the child **inside the interrupt currently
  being handled**, so the child's `op_intrpt_type()` is still `OPC_INTRPT_REMOTE` and its
  `op_intrpt_code()` is still `IPC_INTRPT_TYPE_LINK_FAIL`. That is precisely why `FAST_FALLOVER`
  and the fallover branch of `IDLE`'s enter executives are written as tests on the ambient
  interrupt rather than on an argument.
- It affects exactly **one** connection per observer event — the one whose record is the observer
  client's state pointer — not every child.
- A connection that is not in `Established` is not touched at all.

In the child the code makes `FAST_FALLOVER` — and therefore `ERROR` — true, so the session goes to
`IDLE`, where the fallover branch records `BgpC_Error_Code_Fast_Fallover`, closes TCP, withdraws
every route exchanged on that session, and **sends no NOTIFICATION** (the link is already down).
**VERIFIED** `[conn.c]` (`FAST_FALLOVER`, `ERROR`, IDLE enter execs).

Enabled by the router-wide `Failure Detection Mode` attribute, whose default selects fast external
fallover (§15.1); the per-connection copy is `BgpT_Conn_Info.fast_external_fallover`.
**VERIFIED** `[bgp.h] [bgp.c]`.

Note `FAST_FALLOVER` in the child tests only the interrupt **code**, not the type, so any interrupt
whose code happens to equal `IPC_INTRPT_TYPE_LINK_FAIL` will tear the session down. **VERIFIED**
`[conn.c]` (the macro has no type test, unlike every other condition in that block).

---

## 13. Policy

Policy is applied in exactly one place on each side: the single function
`bgp_support_rte_filter_policy_apply(&rte, route_maps, pre_filter, as_path_filter, rte_received,
&edited, conn_type, local_info)`, called from the import path (§9.6) and from export step 9 (§11.2).
All **VERIFIED** `[sup.c]` line 2150, read in full.

### 13.1 Well-known communities come first

Before any configured policy, and **only on export** (the import call passes `conn_type = None`):

```
if conn_type != None and rte.path_attrs.community_set != none:
    if community set contains NO_ADVERTISE  (0xFFFFFF02): reject
    if community set contains NO_EXPORT     (0xFFFFFF01) and conn_type == Ebgp: reject
    if community set contains NO_EXPORT_SUBCONFED (0xFFFFFF03) and conn_type != Ibgp: reject
```

Note the third rule's condition: it rejects towards **any non-iBGP peer**, which includes
`Confed_Ebgp`. RFC 3065 says NO_EXPORT_SUBCONFED must not be advertised outside the local **member
AS**, and because `Confed_Ebgp` means "another member AS", rejecting there is correct.
`BGPC_COMMUNITY_INTERNET` (0) is never tested. **VERIFIED** `[sup.c]`.

### 13.2 Only one filter kind is applied, and the order depends on direction

This is the single most surprising fact about OPNET's BGP policy engine. The three filter kinds are
chained with **`else if`**, so **exactly one** of them runs:

| direction | precedence (first non-NIL wins) |
|---|---|
| inbound (`rte_received = true`) | 1. route map / route policy  2. AS-path filter  3. prefix / distribute list |
| outbound (`rte_received = false`) | 1. prefix / distribute list  2. AS-path filter  3. route map / route policy |

If none of the three is configured, the route is accepted. **VERIFIED** `[sup.c]` (the two
`if / else if / else if / else` chains, and the comment stating the order and that it is reversed
outbound).

So configuring both a route map and a prefix list on an inbound session means the prefix list is
**never consulted**. A reimplementation must copy this, or the OPNET comparison runs will disagree
wherever two filter kinds are configured together.

### 13.3 Match is evaluated on the original, set is applied to a copy

```
ip_prefix = the route's prefix as a plain IP prefix
copy      = deep copy of rte
... run the chosen filter, passing `rte` as the match target and `copy` as the edit target ...
destroy rte
*rte_pptr = copy
```

The original route is the match target so that a route map's `match` clauses see the unmodified
attributes while its `set` clauses write into the copy. Once the copy has been made the function
replaces the caller's route with it on **every** exit, even when nothing was edited and even when
the route was rejected by a filter. The one exception is the well-known-community block of §13.1,
which returns before the copy is created, so on a NO_EXPORT / NO_ADVERTISE rejection the caller's
pointer is left pointing at the original entry and the caller owns it.
**VERIFIED** `[sup.c]` (the three early `FRET (OPC_FALSE)` statements sit above the
`bgp_support_rte_entry_copy` call).

### 13.4 Prefix / distribute lists

Applied with `Inet_Acl_Apply_Route(list, address, mask, &override)`. The ACL layer can return an
explicit override which outranks the accept/deny the list itself computed:

```
accepted = Inet_Acl_Apply_Route(...)
if override == IpC_Acl_Pre_Override_Permit: accepted = true
elif override == IpC_Acl_Pre_Override_Deny: accepted = false
```

**VERIFIED** `[sup.c]`. The configured attributes are `Receive Prefix/Distribute List` /
`Send Prefix/Distribute List` (and the older names `Receive Distribute List` /
`Send Distribute List`), stored in `BgpT_Acl_Filter_Info.pre_filter_in` / `.pre_filter_out`.
**VERIFIED** `[bgp.h]` (`BgpT_Acl_Filter_Info`), `[bgp.c]` (attribute names).

### 13.5 AS-path filters

Applied with `Ip_Acl_List_As_Apply_Path(list, as_path_as_a_list)`, where the AS path is first
flattened by `bgp_support_rte_entry_access(rte, IpC_Rte_Map_Match_Property_AsPath)` into a plain
list that the ACL layer understands. The list is freed immediately afterwards. Configured as
`Receive Path List` / `Send Path List`, held in `path_filter_in` / `path_filter_out`.
**VERIFIED** `[sup.c] [bgp.h] [bgp.c]`.

OPNET's own AS-path structures for configured filters are `BgpT_Path_List` (a name plus an array of
`BgpT_Path_Term`) and `BgpT_Path_Lists`; a term is `{action (permit/deny), match_condition, path}`
where `match_condition` is `BgpT_Path_Match_Condition` ∈ {Contains=1, StartsWith=2, EndsWith=3} and
`path` is a single AS number. **So an AS-path filter term matches one AS number with one of three
positional conditions — there is no regular-expression support.** **VERIFIED** `[bgp.h]`.

### 13.6 Route maps / route policies

Applied with `Ip_Rte_Policy_List_Apply(ip_module_data, policy_list, match_target, edit_target,
false, IPC_DYN_RTE_BGP, IPC_DYN_RTE_BGP, &edited, local_info)`. The IP module owns the policy
engine; BGP supplies two callbacks. **VERIFIED** `[sup.c]`.

#### 13.6.1 Match callback — `bgp_support_rte_entry_match`

**VERIFIED** `[sup.c]` line 4360, read in full. Supported match properties:

| property | how BGP evaluates it |
|---|---|
| `None` | always matches |
| `IpAddress` | the destination prefix against the configured address/mask, via `inet_rte_map_ip_address_match`; may set an override |
| `AsPath` with `Contains` | scan **the head segment only** for the configured AS number |
| `AsPath` with `StartsWith` | the head segment's first AS equals the configured number |
| `AsPath` with `EndsWith` | the head segment's last AS equals the configured number |
| `AsPath` with `Path_List` | match the flattened AS path against an **array** of AS-path lists; any one matching is a match |
| `Community` | match the route's community list against an **array** of community lists via `Ip_Acl_List_Comm_Apply_List(list, values, exact)`; `exact` is true only when the condition is `Equals`; any one matching is a match. A route with no community set never matches |
| `Redist_Protocol` | true if `IPC_DYN_RTE_BGP` falls inside one of the configured number ranges |
| `Next_Hop` | the NEXT_HOP address against the configured address, with the mask passed as `INETC_SMASK_INVALID` |
| `Metric` | the configured integer compared for **equality** against `multi_exit_disc` |
| anything else | writes the IP layer's "invalid route-map match" log and does not match |

Important: the `AsPath` positional conditions look only at the **head** segment of the AS-path list,
and only ever at that one segment — the same restriction as §12.1. The four ACL-table arguments
(`as_path_table`, `comm_table`, `acl_table`, `prefix_table`) are declared **unused**; the lists come
in through `match_info` instead. **VERIFIED** `[sup.c]` (the `PRG_ARG_UNUSED` wrappers).

"Metric" means MED, and it is an **equality** test only — there is no greater/less comparison.
**VERIFIED** `[sup.c]`.

#### 13.6.2 Set callback — `bgp_support_rte_entry_alter`

**VERIFIED** `[sup.c]` line 3334, read in full. Supported set attributes, each with the three
operations `SetAs`, `AddTo`, `SubtractFrom` unless noted:

| set attribute | target field | operations |
|---|---|---|
| `LocalPref` | `path_attrs.local_pref` | set / add / subtract |
| `Med` and `Metric` (both map to the same case) | `path_attrs.multi_exit_disc` | set / add / subtract |
| `Weight` | `rte.weight` | set / add / subtract |
| `Community` | the community set, via `bgp_support_community_list_array_set` | the operation is passed through |
| `Next_Hop` | `path_attrs.next_hop` | **set only** (the operation is ignored) |
| `AsPath` | prepends via `bgp_support_as_path_prepend` | **prepend only** |
| `Origin` | `path_attrs.origin` | **set only** |
| anything else | writes the IP layer's "invalid route-map set" log and returns failure | |

A NIL route pointer or a NIL value pointer returns failure without touching anything. An
unrecognised operation on LocalPref / Med / Weight returns failure. **VERIFIED** `[sup.c]`.

Note `BgpT_Rtmap_Set_Attr` in the BGP header lists only `LocalPref`, `Med`, `DegreeOfPref` and
`Community`, but the function implements the richer `IpC_Rte_Map_Set_Attr_*` set and does **not**
implement `DegreeOfPref` at all. The BGP-local enum is therefore stale; the IP enum is authoritative.
**VERIFIED** `[bgp.h]` (the enum), `[sup.c]` (the switch, which has no degree-of-preference case).

### 13.7 Community lists

Configured community lists are numbered: `BgpT_Community_List` is `{community_list_number,
num_groups, group_array}` and a `BgpT_Community_Group` is `{permit, num_communities,
communities_array}`. All lists of a node live in one `BgpT_Community_Lists` on
`BgpT_Local_System_Info.community_lists_ptr`. **VERIFIED** `[bgp.h]`.

`bgp_support_community_match(set, condition, list, any_comm)` is the BGP-local matcher;
`bgp_invalid_community_list_number_log_write` and
`bgp_invalid_community_number_string_log_write` are the configuration diagnostics.
**VERIFIED** `[defs.h] [log.h]`.

### 13.8 Policy discard statistic

Both rejection sites — inbound in `bgp_conn_reachability_info_process` and outbound in
`bgp_support_route_send_preprocess` — write **1.0 then 0.0** to the local statistic
`BGP.Policy Discards`.

**A route suppressed by a well-known community is counted as a policy discard.** The §13.1 block
returns `OPC_FALSE` from `bgp_support_rte_filter_policy_apply`, and the caller cannot tell that
apart from a filter rejection: export step 9 writes the statistic on any `OPC_FALSE`. So every
NO_ADVERTISE / NO_EXPORT / NO_EXPORT_SUBCONFED suppression increments the counter once per peer it
was suppressed towards. **VERIFIED** `[sup.c]` (the early `FRET (OPC_FALSE)`s in
`bgp_support_rte_filter_policy_apply`, and the unconditional `op_stat_write` pair in
`bgp_support_route_send_preprocess`'s `== OPC_FALSE` branch).

### 13.9 Route-map configuration diagnostics

`BgpT_Route_Map` is `{map_label, match_list, set_list, action, next_label, next_rte_map_ptr}` — so a
chain of maps linked by label. The configuration checks that produce log messages are
`bgp_invalid_route_map_label_for_neighbor_log_write`,
`bgp_route_map_label_unspecified_log_write`, `bgp_invalid_route_map_entry_log_write`,
`bgp_invalid_next_label_log_write`, `bgp_invalid_match_property_condition_combo_log_write` and
`bgp_invalid_set_attribute_operation_combo_log_write`. The last two carry both the offending
combination and the condition/operation the model substituted instead, so an invalid combination is
**corrected, not rejected**. **VERIFIED** `[bgp.h]` (the structure), `[log.h]` (the signatures,
whose parameters include `new_condition` / `new_oper`).

`bgp_routing_policies_enforced_warning_log_write` is written once per simulation (a static flag
guards it) to warn that policies are in force. **VERIFIED** `[log.c]` line 123 (the static
`policy_warning_printed` flag).

---

## 14. Redistribution and network statements

There are **three** ways a route enters BGP other than from a peer, and they are distinguished by
the route entry's `local_adv_receive_peer_id`:

| source | peer id | admin distance given at creation |
|---|---|---|
| `Network Reachability Information` (the `network` statement) | `BGPC_NETWORK_REACHABILITY_PEER_ID` = −1 | 0 |
| redistribution from another protocol | `BGPC_REDIST_ROUTE_PEER_ID` = −2 | `ibgp_admin_distance` |
| a peer's route file (external-AS stub node) | a real peer id | n/a |

**VERIFIED** `[bgp.h]` (the constants), `[bgp.c]` (`bgp_nlri_for_addr_family_read` passes −1 with
admin 0; the redistribution handler passes `BGPC_REDIST_ROUTE_PEER_ID` with `ibgp_admin_distance`).

### 14.1 `network` statements

`bgp_external_networks_read()` reads `Network Reachability Information` from the IPv4 address-family
attributes and then from the IPv6 ones; VRF NLRI is a documented TODO in the model.
**VERIFIED** `[bgp.c]` line 1273.

Per configured row, `bgp_nlri_for_addr_family_read` does — **VERIFIED** `[bgp.c]`:

```
addr = the configured network address
mask = the configured mask, or derived from the configured prefix length;
       the symbolic value "Auto Assigned" (BGPC_SUBNET_MASK_AUTO_ASSIGN_STR) means derive it
prefix = addr masked with mask
if the IP common route table already has an entry for exactly this prefix:
    attrs = a copy of the shared IGP default path attributes
    attrs.multi_exit_disc = that entry's least cost        # the IGP metric becomes the MED
    rte = route entry (prefix, attrs, peer_id = -1, admin = 0)
else:
    rte = route entry (prefix, the shared IGP default path attributes, peer_id = -1, admin = 0)
insert rte into the Loc-RIB            # overwriting any redistributed route for the same prefix
insert a copy of the prefix into the speaker's nlri_routes list, avoiding duplicates
```

Three facts to carry over:

- **The MED of a `network` route is the IGP metric of the matching IP route**, when one exists, and
  the default MED (0) otherwise. The periodic scan exists partly to notice when that metric changes
  (§12.4).
- The route is inserted **unconditionally**, so a `network` statement always wins over a
  redistributed route for the same prefix. The commentary justifies that by the absence of route-map
  handling on this path — `network` statements are not policy-filtered.
- `network` routes are inserted into the Loc-RIB only; they are **not** pushed into the IP common
  route table, because they exist purely to be advertised. **VERIFIED** `[bgp.c]`
  (`Create_Connection`'s comment on the unported-route list, and the absence of a
  `bgp_update_ip_tables` call on this path).

Validation logs on this path: `bgp_invaid_network_address_log_write` and
`bgp_invaid_subnet_mask_log_write` (both with that spelling). **VERIFIED** `[log.h]`.

### 14.2 Redistribution

#### 14.2.1 Configuration

`bgp_redist_init(addr_family_objid, ip_rte_table, addr_family)` reads
`Redistribution` → child 0 → `Default Metric`, then `Routing Protocols` → child 0, and loops over
**every** value of `IPC_DYN_RTE_*` calling `bgp_redist_set` for each. **VERIFIED** `[bgp.c]` line
3087.

Source protocols, and the attribute label each is read under — **VERIFIED** `[bgp.c]`
`bgp_redist_set`:

| `IPC_DYN_RTE_*` | label in the attribute tree |
|---|---|
| `DIRECTLY_CONNECTED` | `Directly Connected` |
| `STATIC` | `Static` |
| `OSPF` | `OSPF` |
| `EIGRP` | `EIGRP` |
| `IGRP` | `IGRP` |
| `ISIS` | `IS-IS` |
| `RIP` | `RIP` |
| `RIPNG` | `RIPng` |
| `CUSTOM` | no attribute is read at all: a redistribution-matrix entry is installed unconditionally with the compound's `Default Metric` |
| `BGP` | **skipped**, because multiple BGP processes are not supported, so BGP cannot redistribute BGP |
| every other `IPC_DYN_RTE_*` value | falls through the switch's `default:` and is **ignored** — `EXT_EIGRP`, `IBGP`, `DEFAULT`, `TORA`, `AODV`, `OLSR`, `MOBILE_IP`, `LDP`, `LOCAL`, `HAIPE`, `INVALID` |

So although the loop runs over all `IPC_DYN_RTE_NUM` values, at most **nine** sources can ever be
registered: the eight named protocols plus `CUSTOM`. **VERIFIED** `[bgp.c]` `bgp_redist_set`
(the switch and its `default: FOUT`), `include/ip_cmn_rte_table.h` (the full `IPC_DYN_RTE_*` list).

Address-family exclusions, applied before anything else: RIPng is ignored for IPv4; RIP, EIGRP, IGRP
and CUSTOM are ignored for IPv6. **VERIFIED** `[bgp.c]`.

A per-protocol process selector is read for **only two** protocols: `Process Tag` for OSPF (a
*string*, mapped to an index by `ip_ospf_process_tag_index_get`) and `AS Number` for EIGRP (an
integer). Every other protocol — IS-IS and IGRP included — gets `IPC_NO_MULTIPLE_PROC`, and the
row count of its attribute table is forced to 1 even if more rows are configured. **VERIFIED**
`[bgp.c]` `bgp_redist_set` (the two `if` branches and the two `route_proto != EIGRP && != OSPF`
collapses).

#### 14.2.2 Metric

`Default Metric` under the redistribution compound sets the MED applied to redistributed routes that
arrive without one. Its symbolic values are `Not Configured` (−1), `Use IGP Metric`
(`BGPC_REDIST_METRIC_USE_IGP_METRIC` = −2) and plain numbers, with `0` offered in the symbol map;
`BGPC_REDIST_METRIC_USE_DEFAULT_METRIC` = −1 is the per-protocol "use the compound's default"
sentinel. Note that the −1 that stands for `Not Configured` is **not** a macro: it is a local
variable called `BGPC_REDIST_METRIC_NOT_CONFIGURED` declared inside `bgp_redist_set` and initialised
to −1, so a grep of the headers for that name finds nothing. **VERIFIED** `[bgp.c]` (the two
macros, the local variable, and the comment that −1 covers both "Not Configured" and
"Use Default Metric"), `[attr]` (the decoded symbol map: `Not Configured`, `Use IGP Metric`, `0`).

#### 14.2.3 Runtime: the external-route indication

A redistributable route change arrives as an interrupt from IP's common-route-table package. The
attached ICI uses the `ip_ext_route` format, and its `redist info` attribute is an
`IpT_Redist_Ici_Info` holding
the route table, the route-table entry and the redistribution type. The speaker handles it in
`bgp_ext_rte_ind_handle(state)`, reached from the `IP_RTE_IND` transition in either `Init_too` or
`Active` (§3.2). **VERIFIED** `[bgp.c]` line 3702.

```
ici  = the interrupt's ICI;  info = ici."redist info";  destroy the ICI
prefix = copy of info.rte_table_entry.dest_prefix
if the route table is a VRF:
    build a VPNv4 prefix from the VRF's route distinguisher and the IPv4 prefix
    ORIGIN = Igp;  LOCAL_PREF = 100;  MED = 0;  ORIGINATOR_ID = 0.0.0.0
else:
    attrs = default path attributes with ORIGIN = Incomplete
rte = route entry (prefix, attrs, peer_id = -2, admin = ibgp_admin_distance)
... apply the configured redistribution filters / route maps ...
... compare against the existing Loc-RIB entry; install, replace or withdraw ...
```

**The ORIGIN of a redistributed route is `Incomplete` (2) in the ordinary case and `Igp` (0) in the
VRF case.** That matters for decision-process step 5. **VERIFIED** `[bgp.c]` (the two assignments
in `bgp_ext_rte_ind_handle`).

A redistributed route gets the **iBGP** administrative distance, not the eBGP one.
**VERIFIED** `[bgp.c]`.

#### 14.2.4 Route-entry creation defaults

`bgp_support_rte_entry_create(prefix, attrs, peer_id, admin)` — **VERIFIED** `[sup.c]` line 310:

| field | initial value |
|---|---|
| `num_references` | 0 |
| `degree_of_preference` | `BGPC_DEFAULT_DEGREE_OF_PREF` = 100 |
| `weight` | `BGPC_DEFAULT_LOCAL_RTE_WEIGHT` = **32768** |
| `local_adv_receive_peer_id` | the `peer_id` argument |
| `admin` | the `admin` argument |
| `advertising_rtr_as_number` | 0, overwritten by the receive path |

So **every** route starts with weight 32768 and the import path then overwrites it with the peer's
configured weight (§9.6). Locally originated routes keep 32768, which makes them beat any peer route
at decision step 0 unless a peer is configured with a weight of 32768 or more.
**VERIFIED** `[sup.c] [conn.c]`.

Because `degree_of_preference` is initialised to 100 everywhere and nothing in the sources ever
assigns it another value, **decision-process step 1 is effectively inert** in the stock model.
**VERIFIED** `[sup.c]` (grep for `degree_of_preference` finds the initialisation, the comparison in
`best_rte_find`, the print routine and the stale `BgpC_Rtmap_Set_Attr_DegreeOfPref` enum value that
`bgp_support_rte_entry_alter` does not implement — §13.6.2).

### 14.3 External-AS stub nodes and route files

A neighbour row may carry a `Route File` attribute; its default value is the string `NOT_USED`. If it
is anything else, the node is marked as an **external-AS node**
(`is_external_as_node`, and `BgpT_Local_System_Info.external_as_node`) and the file name is stored on
the connection. **VERIFIED** `[bgp.c]` (the comparison against `NOT_USED`), `[attr]` (the default).

Such a node, on reaching `ESTABLISHED`, advertises the routes in that file instead of its Loc-RIB
(§4.14), and the speaker **never propagates** received routes onward (the `is_external_as_node` guard
in `Update Message`, §9.7). It is a traffic-source stand-in for an AS whose real configuration is not
available.

`bgp_conn_route_file_parse(name)` reads the file with `op_prg_gdf_read` and parses one route per
line into `BgpT_Rte_File_Entry` records (`{dest_prefix_ptr, path_attrs_ptr}`), using
`bgp_support_as_path_parse` for the AS-path column. **VERIFIED** `[conn.c]` line 1823, `[bgp.h]`.

`bgp_support_as_path_parse(str, attrs)` — **VERIFIED** `[sup.c]` line 650:

```
if the string contains a '.':
    truncate the string there, discarding the AS_SET part   # aggregation is unsupported
attrs.as_path_list = one empty As_Sequence segment
attrs.as_path_length = 0
if the string is now empty: return
n = (count of ',' in the string) + 1
... parse n comma-separated AS numbers into the segment ...
```

So a route file's AS path is a comma-separated list of AS numbers, optionally followed by a
'.'-introduced set part which is **thrown away**.

Route-file diagnostics: `bgp_route_file_not_specified_log_write`,
`bgp_route_file_does_not_exist_log_write`, `bgp_invalid_line_in_route_file_log_write`.
**VERIFIED** `[log.h]`.

`bgp_conn_route_list_advertise` also makes sure the node's **first loopback interface** address is
advertised, because an AS-aggregated traffic flow needs that loopback to be reachable from the peer.
**VERIFIED** `[conn.c]` (the `loopback_addr_advertised` flag and the comment).

### 14.4 Default-information-originate

`BGPC_CONN_AF_FLAG_DIO` per connection per family, tested with
`bgp_conn_default_originate_is_enabled`. When it is set, `bgp_conn_local_tbl_advertise` calls
`bgp_conn_default_route_advertise()` after the table dump. The model notes that it is implemented for
IPv4 only. A `default_originate_policy_str` is read alongside the flag, so a route map can be
attached to the generated default. **VERIFIED** `[defs.h] [conn.c]` (the call and the IPv6 TODO),
`[bgp.c]` (`default_originate` and `default_originate_policy_str`).

### 14.5 Route installation into IP

`bgp_update_ip_tables(old, new, ip_module_data, delete, update, add, ibgp_proc_id, bgp_proc_id,
ibgp_admin_distance, top_nhlfe, fec, loc_rib)` is the single entry point into the IP module.
**VERIFIED** `[defs.h]` (signature), `[sup.c]` line 5071, `[bgp.c]`
(`bgp_reachable_rte_process` is the only caller on the add path).

The two route-process identities BGP registers with IP are built in `Init`'s exit executives:
`bgp_unique_proc_id` from `IPC_DYN_RTE_BGP` and `ibgp_unique_proc_id` from `IPC_DYN_RTE_IBGP`, both
with `IPC_NO_MULTIPLE_PROC` — i.e. **one BGP process per node, and eBGP and iBGP routes are
distinct route sources in IP's table.** Both are stored on the Loc-RIB as `routeproc_id` and
`ibgp_routeproc_id`. **VERIFIED** `[bgp.c]`.

`bgp_support_route_install(table, cmn_rte_table, dest_prefix)` installs **all** of BGP's routes for
one prefix (for multipath), and is exposed for IP to call back into. **VERIFIED** `[defs.h]`,
`[sup.c]` line 2514.

---

## 15. Attributes: exact names and defaults

The attribute tree is rooted at the module attribute `bgp parameters` (lower case, and that is the
name the model passes to `op_ima_obj_attr_get`). Defaults below were decoded from `bgp.pr.m` by
locating each attribute-name record (a big-endian length prefix immediately followed by the name and
a NUL) and reading the slots that follow it: units string, default value (as a symbolic string or an
IEEE-754 big-endian double), minimum, maximum, then the symbol map as (label, double) pairs. I
verified the slot layout by hand against `xxd` for `Hold Timer`, `Keep Alive Timer` and
`Connect Retry Timer`. Everything in this section is **VERIFIED** `[attr]` for the default and
`[bgp.c]` for the name and the use, except where marked.

### 15.1 Router-wide (`bgp parameters`)

| attribute | type | default | notes |
|---|---|---|---|
| `Status` | symbolic | **Disabled** | symbol map: Enabled / Disabled. **Never read by `bgp.pr.c`** — it gates whether the node model starts a BGP process at all. The `disabled` state variable that drives the `Init → Disabled` transition is set *only* by the router-ID / interface-count test of §3.2, not by this attribute |
| `Start Time` | distribution | **constant (70)** — i.e. 70 s | a distribution attribute, so it can be randomised |
| `AS Number` | integer | from the IP module (`ip_module_data.as_number`), not from a BGP attribute | `BGPC_AS_NUM_AUTO_ASSGN` = −1 means auto-assign |
| `Scan Time` | symbolic/integer | **60** s | symbol map also offers `Not Configured`; `BGPC_TIMER_SCAN_NOT_USED` = −1 |
| `Timers` → `Hold Timer` | double, seconds | **180** | min 3, max 4294967295; symbol map 30 / 60 / 90 / 180 |
| `Timers` → `Keep Alive Timer` | double, seconds | **60** | range 0..4294967295; symbol map 15 / 30 / 60. **The attribute's own description claims it has no effect on simulation because the keepalive is computed as one third of the hold time — that claim is false.** `bgp_sv_init` reads it into `rtr_keepalive_time_sec` and every connection takes it as its starting `keepalive_timer_sec`; hold/3 only ever *lowers* it, during negotiation (§5.4) |
| `Timers` → `Connect Retry Timer` | double, seconds | **120** | min 1; symbol map 120 / 200 |
| `Timers` → `Min Route Advertisement Interval` | double, seconds | **30** | symbol map 30 / 60 / 90 |
| `Confederation Configuration` → `Confederation ID` | symbolic/integer | **Unassigned** | `BGPC_INVALID_CONFED_ID` = −1 |
| `Confederation Configuration` → `Confederation Peers` | table of AS numbers | empty | becomes `BgpT_Confed_Peer_List` |
| `Cluster ID` | symbolic/address | **Not Configured** | setting it makes the node a route reflector |
| `Client-to-Client Reflection` | symbolic | **Enabled** | symbol map Enabled / Disabled |
| `Send-Community` (router level) | symbolic | **None** | symbol map None / Both / Standard / Extended |
| `Next Hop Self` (router level) | symbolic | **Disabled** (0) | symbol map Disabled = 0 / Enabled = 1 / Disable Inherited = 2. **Never read by either process model**: next-hop-self is resolved per neighbour per family with the neighbour-level value as the only fallback (§11.3), so this row belongs with §15.1.1 |
| `Default Metric` (router level) | symbolic/integer | **Not Configured** | |
| `Failure Detection Mode` | symbolic | **Fast External Fallover** | symbol map `Not Configured` / `Fast External Fallover` / `Timer Triggered`; `BGPC_FAST_EXTERNAL_FALLOVER` = 0 is the first symbol's value, so **fast external fallover is on by default**. Read once per node from the global-properties object and copied to every connection as `BgpT_Conn_Info.fast_external_fallover = (mode == BGPC_FAST_EXTERNAL_FALLOVER)` — so it is router-wide, not per peer, despite living on the per-connection record |

#### 15.1.1 Router-wide attributes the discrete-event model never reads

The table above lists the router-wide attributes the process model actually reads. `bgp parameters`
carries a second, larger group that exists for the flow-analysis engine and for configuration
import, and that `bgp.pr.c` never touches. A port must accept them and ignore them, so they are
listed here rather than left out, because a reader who finds them in a scenario file would
otherwise assume they do something. All **VERIFIED** `[attr]` (decoded) and **VERIFIED absent**
from `[bgp.c]` by name grep.

| attribute (or compound) | decoded default | note |
|---|---|---|
| `Route Selection Preferences` → `MED Comparison` | `Only for Routes from same AS` | the other symbols are `Always Compare` and `Only for Routes from same AS or Confederation`; the comparator of §10 implements only the default |
| `Route Selection Preferences` → `AS Path Consideration` | `Include` | other symbol `Multipath Relax` |
| `Route Selection Preferences` → `Router ID Consideration` | `Ignore` | other symbol `Include` |
| `Route Selection Preferences` → `Missing AS Path` | `Treat as Best` | other symbol `Treat as Worst` |
| `Route Selection Preferences` → `Missing MED` | `Treat as Best` | other symbol `Treat as Worst` |
| `Route Selection Preferences` → `MED Confed Comparison` | `Disabled` | |
| `Route Selection Preferences` → `Cost Community Consideration` | `Not Configured` | |
| `Graceful Restart` → `Status` | `Disabled` | symbol map `Not Configured` / `Disabled` / `Enabled`; see §18.5 row 54 |
| `Graceful Restart` → `Purge Time` | 600 | |
| `Graceful Restart` → `Restart Time` | 120 | |
| `Graceful Restart` → `Stalepath Time` | 360 | |
| `Graceful Restart` → `Graceful Reset` | `Disabled` | |
| `Log Neighbor Changes` | `Enabled` | |
| `Maximum Neighbor` | 1024 | |
| `Redistribute Internal` | `Disabled` | |
| `Update Delay` → `Value` / `Always` | 120 / `No` | |
| `Write Limit` → `Group Limit` / `Global Limit` / `Desynchronize` | 5000 / 25000 / `No` | |
| `Timers` → `Min AS Origination Interval` | 5 | the attribute's own description says it does not affect simulation behaviour |
| `Enforce First AS` | `Enabled` | |
| `Session Open Mode` | `Not Configured` | symbols `Active` / `Passive` / `Both` / `None`; §6.3 is unconditionally "both" |
| `Shutdown`, `TTL Security`, `Prefix Limit`, `Socket Receive Buffer Size`, `Socket Send Buffer Size`, `BGP Size`, `External Paths`, `Default Information Originate` | various | none read by the process model; `Prefix Limit` says so in its own description |

This list is not a claim to be exhaustive — it is what a pass over the decoded attribute interface
turned up, and anything else in the tree should be assumed to be in the same category until a grep
of `[bgp.c]` shows otherwise.

### 15.2 Per address family (`Address Family Parameters` row → `Address Family Properties`)

| attribute | type | default | notes |
|---|---|---|---|
| `Address Family` | symbolic | — | the integer codes are `BGPC_ADDR_FAMILY_ATTR_IPV4` = 0, `..._VPNV4` = 1, `..._IPV6` = 4. Any other value writes the "unsupported address family" log and the row is skipped |
| `VRF Name` | string | `None` | a non-`None` value on an IPv4 family at a PE node marks the peer as a VRF site |
| `Administrative Weight (EBGP)` | integer | **20** | symbol map 20 / 90 / 100 / 110 / 115 / 120 / 170 / 220 |
| `Administrative Weight (IBGP)` | integer | **200** | symbol map 20 / 90 / 100 / 110 / 115 / 120 / 170 / **200** / 220 — not the same map as the eBGP one, which offers neither 200 nor its own default twice |
| `Network Reachability Information` | table | empty | the `network` statements (§14.1); the mask column accepts `Auto Assigned` |
| `Redistribution` → `Default Metric` | symbolic/integer | **Not Configured** | symbol map `Not Configured` / `Use IGP Metric` / `0` |
| `Redistribution` → `Routing Protocols` | compound | per §14.2.1 | |
| `Routing Policies` | compound | — | the route maps |

The two administrative-weight defaults are the familiar Cisco values and they become
`admin_distance` and `ibgp_admin_distance` on the speaker, and `BgpT_Rte_Table.ibgp_admin` on the
Loc-RIB. **VERIFIED** `[bgp.c]` (the two reads and the assignments).

An address family may be declared only **once** per neighbour; a duplicate row is skipped. A VPNv4
family requires an IPv4 neighbour address. **VERIFIED** `[bgp.c]`
`bgp_nbr_addr_family_params_read`.

### 15.3 Per neighbour (`Neighbors` row → `Neighbor Properties`)

| attribute | type | default | notes |
|---|---|---|---|
| `IP Address` | address | — | the peer |
| `Remote AS` | symbolic/integer | **Not Configured** | also offers `None`; unset means learn it from the OPEN. `BGPC_AS_NUM_UNASSIGNED` = −2, `BGPC_DEFAULT_AS_NUMBER` = 0 |
| `Description` | string | — | used only in log messages |
| `Timers` → `Hold Timer` | double, seconds | see below | a value ≤ 0, or an unresolved attribute, falls back to the router-wide setting |
| `Timers` → `Keep Alive Timer` | double, seconds | see below | same fallback |
| `Update Source` | string | **Not Used** | accepts either an interface name or a bare address; the strings `Default` and `Not Used` both mean "leave it unset and take whatever local address TCP picked" (§6.4) |
| `EBGP Multihop` | symbolic/integer | **Not Configured** | symbol map `Not Configured` / `No EBGP Multihop` (= `BGPC_NO_EBGP_MULTIHOP` = −1) / `EBGP Multihop with Default TTL` (= `BGPC_DEFAULT_EBGP_MULTIHOP` = −2) / a TTL number |
| `Allow Own AS Number` | symbolic | **Disabled** | symbol map `Default` / `Disabled` / `Enabled` — a toggle, not a count of permitted occurrences. Any value > 0 sets `BGPC_CONN_FLAG_ALLOW_AS_IN` (§9.5) |
| `AS Override` | symbolic | **Disabled** | a value > 0 sets `BGPC_CONN_FLAG_AS_OVERRIDE` |
| `Route File` | string | **NOT_USED** | anything else makes this an external-AS stub node (§14.3) |
| `Use Neighbor Group` / `Use Neighbor Template` | string | — | attribute inheritance for IOS-XR-style nodes only |
| `Address Family Parameters` | table | — | per-family neighbour settings, below |
| `Routing Instance / VRF Name` | string | — | |

### 15.4 Per neighbour per address family

| attribute | type | default | notes |
|---|---|---|---|
| `Next Hop Self` | symbolic | **Not Configured** = −1 | symbol map `Not Configured` = −1 / `Disabled` = 0 / `Enabled` = 1 / `Disable Inherited` = 2; sets `BGPC_CONN_AF_FLAG_NHS` for ANY non-zero resolved value (§11.3). The neighbour-level attribute of the same name is the only fallback, and there only `Enabled` counts |
| `Send-Community` | symbolic | **Not Configured** (neighbour level) / **None** (group level) | symbol map `None` / `Both` / `Standard` / `Extended`; sets the four `SEND_COMM*` / `SEND_EXTCOMM*` flags (ibgp and ebgp separately on non-XR nodes; XR nodes get eBGP control only and iBGP always on) |
| `Min Route Advertisement Interval` | double, seconds | see §15.4.1 | a value ≤ 0 falls back to the router-wide value, then to 30 (eBGP) or 5 (iBGP) |
| `Route Filters` → `Receive Prefix/Distribute List` | ACL name | — | → `pre_filter_in` |
| `Route Filters` → `Send Prefix/Distribute List` | ACL name | — | → `pre_filter_out` |
| `Route Filters` → `Receive Path List` | AS-path list name | — | → `path_filter_in` |
| `Route Filters` → `Send Path List` | AS-path list name | — | → `path_filter_out` |
| `Routing Policies` → `Route Map / Route Policy` + `Applicable Direction` | names | — | → `incoming_update_pib` / `outgoing_update_pib` |
| route-reflector client flag | symbolic | off | sets `BGPC_CONN_AF_FLAG_RR_CLIENT`; the per-peer client-to-client toggle sets `BGPC_CONN_AF_FLAG_CLI_TO_CLI_REFL` |
| default-information-originate | symbolic + policy string | off | sets `BGPC_CONN_AF_FLAG_DIO` |
| peer weight | integer | — | copied to `BgpT_Conn_Addr_Family_Info.weight` and stamped on every received route |

The older attribute names `Receive Distribute List` and `Send Distribute List` are also read, so both
spellings exist in the tree. **VERIFIED** `[bgp.c]` (both names appear in the attribute-read set).

#### 15.4.1 Two different per-neighbour timer trees, with different defaults

`bgp.pr.m` carries the per-neighbour timers **twice**, under different parents, and they do not
agree. `bgp_nbr_session_attribute_get` resolves whichever one the node's vendor flavour exposes, so
a port must carry both. **VERIFIED** `[attr]` (the two decoded attribute records at distinct file
offsets, one inside the `Session Groups` / `Session Templates` subtree and one inside
`Neighbors → Neighbor Properties → Timers`).

| attribute | IOS-XR-style session tree | classic `Neighbor Properties → Timers` tree |
|---|---|---|
| `Hold Timer` | default `Not Configured`; symbol map `Not Configured` / 30 / 60 / 90 / **180** | default **`Same as Router-Wide Setting`**; symbol map `Default` / `Same as Router-Wide Setting` / 90 / 150 |
| `Keep Alive Timer` | default `Not Configured`; symbol map `Not Configured` / 15 / 30 / 60 | default **`Same as Router-Wide Setting`**; symbol map `Default` / `Same as Router-Wide Setting` / 10 / 30 |
| `Min Route Advertisement Interval` | default `Not Configured`; symbol map `Not Configured` / `External Peers (30 secs)` = 30 / `Internal Peers (5 secs)` = 5 | default **`Same as Router-Wide Setting`**; symbol map `Same as Router-Wide Setting` / 10 / 20 / 30 |

Two further facts from the decode:

- The classic tree's `Hold Timer` and `Keep Alive Timer` descriptions both state that the attribute
  does not affect simulation behaviour. That is **wrong**: `bgp_nbr_addr_family_params_read` reads
  both and a resolved positive value overrides the router-wide one. Treat the descriptions as stale.
- Neither MRAI record carries a maximum of 600; an earlier draft of this document asserted one and
  it was not in the file.

### 15.5 Groups and templates

`Address Family Groups`, `Neighbor Groups`, `Neighbor Templates`, `Session Groups`,
`Session Templates`, `Groups` and `Templates` are all read, and `bgp_nbr_session_attribute_get(objid,
"<sub-compound or NIL>", "<attribute>", &value, type)` is the resolver that walks them. The four
`BGPC_ATTR_TYPE_*` codes it takes are `INT` = 0, `DBL` = 1, `STR` = 2, `TOGGLE` = 3, and the three
`BGPC_ATTR_GROUP_TYPE_*` codes are `AF` = 0, `NBR` = 1, `SESSION` = 2, `NONE` = 3. Inheritance
applies to IOS-XR-style nodes; the model states plainly that non-XR devices have no group
inheritance for the per-family settings. **VERIFIED** `[bgp.c]` (the constants, the resolver's
signature and call sites, and the comment).

### 15.6 Simulation-level attributes

| attribute | default | effect |
|---|---|---|
| `BGP Configuration Log Message Limit` | 25 | cap on configuration-category log entries |
| `BGP Protocol Log Message Limit` | 25 | cap on protocol-category log entries |
| `BGP Results Log Message Limit` | 25 | cap on results-category log entries |
| `BGP Low-Level Log Message Limit` | — | **defined but never read** |
| `IP Routing Table Export/Import` | — | the global `routing_table_import_export_flag`; the value `IP_RTE_TABLE_IMPORT` sends BGP to the `Import_rte_table` state |
| `BGP Sim Efficiency Mode` | off | an integer simulation attribute, read once per simulation behind a static `bgp_sim_efficiency_mode_initialized` guard, into `bgp_sim_efficiency_enabled`; suppresses Hold and KeepAlive timers and the periodic scan (§5.3, §12.4) |

**VERIFIED** `[log.h]` (the four limit macro names), `[log.c]` (the three reads and the default
value 25 for each, and the absence of any read of the low-level limit), `[bgp.c]`
(`routing_table_import_export_flag`, `bgp_sim_efficiency_enabled`).

**A defect to be aware of:** the read of the results limit passes the *configuration*-limit
attribute name. So setting `BGP Results Log Message Limit` has no effect, and setting
`BGP Configuration Log Message Limit` changes both. **VERIFIED** `[log.c]`
`bgp_notif_log_handles_init` (the third `op_ima_sim_attr_get` call uses `BGPC_CONF_LOG_LIMIT`).

### 15.7 Routing-table export to reports

`Status` / `Export Time(s) Specification` / `Once at End of Simulation` /
`Export at End of Simulation` configure whether and when the BGP routing table is exported as a
simulation report; the default is **Disabled**. `bgp_rte_table_to_ot_export` schedules the export
calls and `bgp_ot_rte_table_export(local_info, table, node_name, code)` writes them.
**VERIFIED** `[attr]` (the decoded symbol maps and default), `[bgp.c]` line 4591, `[ot.h]`.

---

## 16. Statistics

All registrations are in `bgp_stats_register()`. **VERIFIED** `[bgp.c]` lines 890–946, read in full.

### 16.1 Local (per-node) statistics

| registered name | index | displayed name after rename | units | written when |
|---|---|---|---|---|
| `BGP.Traffic Sent (bits/sec)` | none | unchanged | bits/s | every message sent |
| `BGP.Traffic Received (bits/sec)` | none | unchanged | bits/s | every message received |
| `BGP.Traffic Sent (packets/sec)` | `BGPC_TRAF_STAT_INDEX_TOTAL` = 0 | `Traffic Sent (packets/sec)` | packets/s | every message sent |
| `BGP.Traffic Received (packets/sec)` | 0 | `Traffic Received (packets/sec)` | packets/s | every message received |
| `BGP.Traffic Sent (packets/sec)` | `BGPC_TRAF_STAT_INDEX_UPDATES` = 1 | `Updates Sent (packets/sec)` | packets/s | an UPDATE is sent |
| `BGP.Traffic Received (packets/sec)` | 1 | `Updates Received (packets/sec)` | packets/s | an UPDATE is received |
| `BGP.Traffic Sent (packets/sec)` | `BGPC_TRAF_STAT_INDEX_NOTIFS` = 2 | `Notification Messages Sent (packets/sec)` | packets/s | a NOTIFICATION is sent |
| `BGP.Traffic Received (packets/sec)` | 2 | `Notification Messages Received (packets/sec)` | packets/s | a NOTIFICATION is received |
| `BGP.Traffic Sent (packets/sec)` | `BGPC_TRAF_STAT_INDEX_KEEPALIVES` = 3 | `Keepalive Messages Sent (packets/sec)` | packets/s | a KEEPALIVE is sent |
| `BGP.Traffic Received (packets/sec)` | 3 | `Keepalive Messages Received (packets/sec)` | packets/s | a KEEPALIVE is received |
| `BGP.Policy Discards` | none | unchanged | routes (count, as a 1-then-0 pulse) | a route is rejected by an inbound or outbound policy (§13.8) |

Two statistic names (`BGP.Traffic Sent (packets/sec)` and `BGP.Traffic Received (packets/sec)`) are
each registered **four times** with different indices, and the per-message-type indices are then
renamed. So the on-disk statistic family is a four-element vector per direction, with element 0 the
total and 1/2/3 the per-type counts. Our results module must support the same pattern: one
registered statistic name, several indices, per-index display names. **VERIFIED** `[bgp.c]` (the
ten `op_stat_reg` calls and the eight `op_stat_rename` calls).

**There is no per-type sent/received statistic for OPEN messages.** `BgpC_Packet_Type_Open` is
counted only in the totals. **VERIFIED** `[conn.c]`
`bgp_conn_traffic_sent_stats_update` (the per-type branch covers KeepAlive, Update and Notification
only).

### 16.2 Global statistics

| name | units | registered as |
|---|---|---|
| `BGP.Traffic Sent (bits/sec)` | bits/s | `OPC_STAT_GLOBAL`, no index |
| `BGP.Traffic Received (bits/sec)` | bits/s | `OPC_STAT_GLOBAL`, no index |

Held in the file-scope handles `bgp_global_traffic_sent_stat_hndl` and
`bgp_global_traffic_rcvd_stat_hndl`. The header also declares
`bgp_global_updates_sent_stat_hndl` and `bgp_global_updates_rcvd_stat_hndl`, which are **never
registered and never written** — dead declarations. **VERIFIED** `[bgp.c]` (the two
`op_stat_reg(..., OPC_STAT_GLOBAL)` calls and the four global declarations), `[conn.c]` (the
`extern` declarations).

### 16.3 Convergence statistics

Registered by the `oms_routing_convergence` package, not by BGP, using the two name sets BGP hands
it. **VERIFIED** `[bgp.c]` lines 164–175:

| set | names |
|---|---|
| per-router | `BGP.Router Convergence Duration`, `BGP.Router Convergence Activity` |
| network-wide (the parent set) | `BGP.Network Convergence Duration (sec)`, `BGP.Network Convergence Activity` |

They are driven by `oms_routing_convergence_event_trigger(OmsC_Protocol_BGP, handle, now, nil)`,
fired from **four** sites (§9.8). "Activity" is a 0/1 indicator of whether the Loc-RIB is still
changing; "Duration" is the measured convergence interval in seconds. **VERIFIED** `[sup.c]` (three
sites) and `[bgp.c]` (the fourth, in the periodic scan); the precise shape of the two output series
is **UNVERIFIED** because it is computed inside the `oms_routing_convergence` package, which I did
not read.

### 16.4 The dead route-count statistic

`BgpT_Stat_Handle.num_rte_entries_local_stat_hndl` is declared in the handle structure but is
**never registered and never written**. A grep of all five BGP source files finds no other
reference. So **OPNET 14.5 publishes no "number of BGP routing-table entries" statistic**, despite
the field name suggesting one. **VERIFIED** `[bgp.h]` (the field), and the grep.

### 16.5 The 1-then-0 pulse convention

Every count-style statistic is written as a value followed immediately by `0.0` at the same
simulated time: `op_stat_write(h, 1.0); op_stat_write(h, 0.0);`. Traffic in bits does the same with
the bit count. This is how OPNET turns a point event into a rate series that the collection layer can
time-average, and it doubles the sample count. Our results module must reproduce the pulse exactly,
or every per-second rate will be computed from half as many samples and the averages will differ.
**VERIFIED** `[conn.c]` `bgp_conn_traffic_sent_stats_update` (every write is paired), `[sup.c]` and
`[conn.c]` (the policy-discard writes).

---

## 17. Log messages

### 17.1 Log handles

Five handles, created once per simulation behind a static guard. **VERIFIED** `[log.c]`
`bgp_notif_log_handles_init`:

| handle | category | model name | subcategory | severity | limit |
|---|---|---|---|---|---|
| `bgp_prot_error_loghndl` | `OpC_Log_Category_Protocol` | `BGP` | `Protocol_Error` | default | protocol limit (25) |
| `bgp_prot_warning_loghndl` | `OpC_Log_Category_Protocol` | `BGP` | `Protocol_Warning` | default | protocol limit (25) |
| `bgp_config_error_loghndl` | `OpC_Log_Category_Configuration` | `BGP` | `Model_Configuration_Error` | explicitly set to `PrgC_Log_Severity_Error` | configuration limit (25) |
| `bgp_config_warning_loghndl` | `OpC_Log_Category_Configuration` | `BGP` | `Model_Configuration_Warning` | default | configuration limit (25) |
| `bgp_results_warn_loghndl` | `OpC_Log_Category_Results` | `BGP` | `Unexpected_Results` | default | results limit (25) |

`bgp_kp_error_loghndl` is declared but never created. **VERIFIED** `[log.c]` (the declaration at
line 42 and the absence of a creation call).

At least one log entry is written with the option mask
`OPC_LOG_ENTRY_OPTION_NO_EVENT | OPC_LOG_ENTRY_OPTION_NO_TIME | OPC_LOG_ENTRY_OPTION_NO_NODE`, i.e.
a simulation-wide summary entry with no event, time or node attribution. **VERIFIED** `[log.c]`
line 1473.

### 17.2 The complete set of log writers

Every public function in `bgp_notif_log_support.h`, with what it reports (my words) and the
parameters it carries. **VERIFIED** `[log.h]` for the full list and every signature.

**Transport and session**

| function | reports | carries |
|---|---|---|
| `bgp_transport_open_unsuccessful_log_write` | the TCP open to a peer failed and will be retried | peer address, ConnectRetry value |
| `bgp_max_connect_retry_count_reached_log_write` | the retry cap (3) was hit, so this session will not be reattempted | peer address |
| `bgp_hold_timer_value_changed_log_write` | the negotiated hold time differs from the configured one | old value, new value, peer address |
| `bgp_attempt_to_create_duplicate_connection_log_write` | a second connection to the same peer was requested | peer address, row index |
| `bgp_attempt_to_create_bad_connection_log_write` | a neighbour row cannot produce a usable session | node objid, local AS, remote address, row index, remote AS, a description |
| `bgp_connection_attempt_from_unallowed_addess_log_write` | an inbound open came from an address that is not configured (note the spelling of "addess") | remote address |
| `bgp_unmatched_connection_request_received_warn` | the same situation, as the warning actually used in `Open Indication` (§3.6) | node objid, remote address |
| `bgp_conn_no_local_interface_log_write` | no local interface matches the peer address, so no source address could be chosen | peer address |
| `bgp_as_number_mismatch_error_log_write` | the peer's OPEN carried an AS number other than the configured one | peer address, expected AS, received AS |
| `bgp_invalid_remote_as_number_for_neighbor_log_write` | the configured remote AS is not usable | peer address, AS number |
| `bgp_unassigned_remote_as_number_log_write` | a neighbour has no remote AS configured | — |
| `bgp_invalid_update_source_log_write` | the configured update source resolves to nothing valid | the string, the row index, an address string, a description |
| `bgp_non_directly_connected_ebgp_neighbor_log_write` | an eBGP peer is not on a directly connected subnet and multihop is not configured | two strings, an int |
| `bgp_notif_no_rtr_id_log_write` / `bgp_no_rtr_id_log_write` | BGP cannot start because the node has no router ID (this is the `rtr_id_log` action on the `Init → Disabled` transition, §3.2) | — |
| `bgp_pkt_being_ignored_log_write` | a received packet is being discarded | — |

**Policy and configuration**

| function | reports |
|---|---|
| `bgp_routing_policies_enforced_warning_log_write` | policies are in force (written at most once per simulation) |
| `bgp_invalid_route_map_label_for_neighbor_log_write` | a neighbour references a route-map label that does not exist |
| `bgp_route_map_label_unspecified_log_write` | a route-map row has no label |
| `bgp_invalid_route_map_entry_log_write` | a route-map row is malformed |
| `bgp_invalid_next_label_log_write` | a route map's continuation label does not resolve |
| `bgp_invalid_match_property_condition_combo_log_write` | a match property and condition cannot be combined; reports the substitute condition used instead |
| `bgp_invalid_set_attribute_operation_combo_log_write` | a set attribute and operation cannot be combined; reports the substitute operation used instead |
| `bgp_invalid_ip_addr_value_log_write` | a route map's address value does not parse |
| `bgp_invalid_community_list_number_log_write` | a route map references an undefined community list |
| `bgp_invalid_community_number_string_log_write` | a configured community string does not parse |
| `bgp_invalid_set_community_value_log_write` | a route map's set-community value does not parse |
| `bgp_invaid_network_address_log_write` | a `network` statement's address does not parse (note the spelling) |
| `bgp_invaid_subnet_mask_log_write` | a `network` statement's mask does not parse (note the spelling) |
| `bgp_client_list_empty_log_write` | this node is a route reflector with no clients configured |
| `bgp_no_ipv4_addr_family_log_write` | no IPv4 address family is configured where one is required |
| `bgp_unsupported_addr_family_log_write` | an address-family row names a family this model does not implement |

**Route files and VPN**

| function | reports |
|---|---|
| `bgp_route_file_not_specified_log_write` | an external-AS node has no route file named |
| `bgp_route_file_does_not_exist_log_write` | the named route file could not be opened |
| `bgp_invalid_line_in_route_file_log_write` | one line of a route file could not be parsed; carries the neighbour, the file name and the line |
| `bgp_no_valid_lsp_between_nodes` | no label-switched path exists to a destination that needs one |
| `bgp_no_conn_to_msfc_alt_nbr_log_write` | a multilayer-switch alternate-neighbour session is missing |

`BgpT_Nbr_Log_Info` (`{char ip_address[16]; int row_index;}`) is the record the log package uses to
defer a per-neighbour message until it can be aggregated; note the 16-byte address buffer, which is
IPv4-dotted-quad sized. **VERIFIED** `[log.h]`.

### 17.3 Deferred, aggregated logging

At least one writer schedules the actual log emission as a procedure call rather than writing it
inline: `bgp_unmatched_connection_request_received_warn` records the instance and
`bgp_unmatched_connection_request_received_log` (a file-static callback) emits one combined entry
later. Our logging layer needs the same deferral so that N identical misconfigurations produce one
entry listing N instances rather than N entries. **VERIFIED** `[log.c]` (the static prototype at
line 46 and the `op_intrpt_schedule_call` that drives it).

### 17.4 ODB trace tags

The model exposes named traces that gate all its diagnostic printing, checked with
`op_prg_odb_ltrace_active`. **VERIFIED** `[conn.c] [sup.c]`:

| trace name | what it enables |
|---|---|
| `bgp` | the general per-event narration in every FSM state |
| `bgp_send` | the sending side (OPEN/KEEPALIVE/NOTIFICATION/UPDATE emission, teardown reasons) |
| `bgp_receive` | the receiving side (reachability received, packets ignored) |
| `bgp_mrai` | MRAI delays only — which prefix is held and until when |
| `per_prefix_distance` | the per-prefix administrative-distance parsing in `Create_Connection` |
| `<prefix string>` | with `BGPD_PREFIX_TRACE` compiled in, a trace named after a prefix string enables tracing for that one prefix (`bgp_support_prefix_trace_active`); in a normal build the function is a macro that always returns false |

Each child process also sets a process tag, visible in the debugger, of the shape
`"<STATE> [ <CONNTYPE> (<peer id>) -> <peer address> AS <peer AS> ]"`, built by
`bgp_conn_tag_set()` and refreshed on entry to every state when `op_sim_debug()` is true. The
route-reflector client label in that tag is **commented out**, so the trailing field is always
empty. **VERIFIED** `[conn.c]` `bgp_conn_tag_set`.

### 17.5 Fatal errors

`bgp_support_fatal_error(const char*)` / `bgp_fatal_error(...)` end the simulation. The places that
call it are, from the FSM blocks: missing argument memory in `IDLE`, `OPEN_SENT`, `OPEN_CONFIRM` or
`ESTABLISHED` exit executives; an unexpected interrupt type in `OPEN_SENT`, `OPEN_CONFIRM` or
`ESTABLISHED`; a missing transport ICI in `Data Arrival`; a missing remote address in
`Open Indication`; and scheduling a timer that is already live (§5.1). An unsupported address family
in the prefix-size calculation calls `op_sim_end` directly. **VERIFIED** `[conn.c] [bgp.c] [sup.c]`
(every call site named).

Our port should turn each of these into a hard assertion, because each marks an internal invariant
rather than a configuration problem — with one exception, the missing-connection case in
`Data Arrival` and `Update Message`, which OPNET deliberately **downgraded** from fatal to a silent
drop (§6.5); the superseded `bgp_fatal_error` calls are still in the source, commented out.
**VERIFIED** `[bgp.c]` (the two commented-out calls).

---

## 18. Deliberate simplifications versus RFC 4271

Each row says what the standard requires, what OPNET 14.5 does, and the evidence. "Deliberate"
means the model records the choice in its own commentary or in a packet-field description; "defect" means the
code does something its own comments say it should not.

### 18.1 Message formats

| # | RFC 4271 / related | OPNET 14.5 | kind | evidence |
|---|---|---|---|---|
| 1 | message type codes OPEN 1, UPDATE 2, NOTIFICATION 3, KEEPALIVE 4 | 1 / 3 / 4 / 2 | simplification (internal enum put on the wire) | `[pk]` the four `Type` defaults |
| 2 | OPEN Version is 1 octet | 2 octets, and never written | simplification | `[pk] [conn.c]` |
| 3 | OPEN Hold Time is a 2-octet unsigned integer of seconds | a 16-bit **floating-point** field | simplification | `[pk]` (type `floating point`) |
| 4 | OPEN carries optional parameters, in particular capabilities (RFC 5492) | `Optional Prameter Length` and `Optional Parameters` are both **0 bits and unset**; no capability negotiation exists | deliberate | `[pk]` (both fields' descriptions say optional parameters are unused) |
| 5 | multiprotocol support is negotiated by capability | configured statically per neighbour per address family | deliberate | §15.4 |
| 6 | an UPDATE may carry many NLRI prefixes | **at most one** | deliberate | `[pk]` (the `NLR Information` description), `[conn.c]` |
| 7 | UPDATE's Withdrawn Routes Length and Total Path Attribute Length are real | both present but never written or read | deliberate | `[pk]` (both descriptions) |
| 8 | NOTIFICATION carries an error code **and** a subcode | `Error Subcode` exists and is **never written**; only two error codes are ever sent (3 = hold-time expiry, 8 = cease) | simplification | `[conn.c]` |
| 9 | NOTIFICATION Data is variable length | a fixed 152-bit integer field, never written | simplification | `[pk]` |
| 10 | the 16-octet Marker is used for authentication in BGP-3 and must be all ones in BGP-4 | an `information` field; never written or checked | simplification | `[pk]` |
| 11 | attribute length may be 1 or 2 octets (the Extended Length flag) | always charged as 1 octet | deliberate | `[bgp.h]` (`BGPC_PATH_ATTR_LENGTH_SIZE` with that comment) |
| 12 | ORIGIN's value is 1 octet | charged as 4 octets in the size calculation | simplification | `[bgp.h]` (`BGPC_PATH_ORIGIN_SIZE` = 32) |
| 13 | AS numbers may be 4 octets (RFC 6793) | 2 octets everywhere | simplification | `[bgp.h]` (`BGPC_AS_NUMBER_SIZE` = 16) |

### 18.2 Path attributes

| # | RFC | OPNET 14.5 | kind | evidence |
|---|---|---|---|---|
| 14 | ATOMIC_AGGREGATE (6) and AGGREGATOR (7) | **not modelled at all** | deliberate, because aggregation is not implemented | `[bgp.h] [sup.c] [conn.c]`, §12.3 |
| 15 | route aggregation | **not implemented**; an AS_SET read from a route file is discarded | deliberate | `[sup.c]` `bgp_support_as_path_parse` |
| 16 | standard and extended communities are separate attributes | one 64-bit array, split only when the size is computed | simplification | `[bgp.h] [sup.c]` |
| 17 | the MED size term should test the MED | it tests LOCAL_PREF | **defect** | `[sup.c]`, §7.4.2 |
| 18 | the extended-community size term should multiply by the extended count | it multiplies by the standard count | **defect** | `[sup.c]`, §7.4.2 |

### 18.3 Finite state machine

| # | RFC 4271 | OPNET 14.5 | kind | evidence |
|---|---|---|---|---|
| 19 | the six states, with explicit `ManualStart` / `ManualStop` and `AutomaticStart` events | six states plus a forced `Init`; events are OPNET interrupts, and there is no administrative stop | simplification | `[conn.c]`, §4.2 |
| 20 | `ConnectRetryCounter` grows without a cap and `ConnectRetryTimer` backs off exponentially | a hard cap of 3 attempts (`MAX_CONNECT_RETRY_COUNT`) and no exponential back-off. **Corrected by the `bgp` module:** the session does *not* stay in `IDLE` for good — the give-up takes the TCP-abort branch of §4.4 (the `MAX_RETRY_COUNT_REACHED` branch above it is unreachable), which arms the Restart timer whenever this node opened actively, so the cap-plus-60-s cycle repeats indefinitely | deliberate, with a defect | `[conn.c]` (the counter reset at the top of `IDLE`'s enter executives, and the comment next to `RESTART_TIMER_VALUE`) |
| 21 | `Active` means "listening for an inbound connection" | `ACTIVE` means "the outbound open failed, wait out ConnectRetry" | simplification | `[conn.c]`, §4.8 |
| 22 | collisions are resolved in `OpenSent`, `OpenConfirm` and `Established` | only in `OpenConfirm` and `Established`; any other state means "not a collision" | simplification | `[bgp.c]`, §3.5 |
| 23 | on a collision tie the comparison is on BGP identifiers; equal identifiers are an error | strictly `peer_id > my_id`, so an exact tie keeps the locally initiated connection | simplification | `[bgp.c]` |
| 24 | an AS mismatch in an OPEN is OPEN Message Error / Bad Peer AS | NOTIFICATION with code `Cease` | simplification | `[conn.c]`, §4.11 |
| 25 | both ends must be configured for a session to come up | if the local peer AS is unconfigured and the node is in a confederation, the OPEN is deferred until the peer's OPEN arrives, so one-sided configuration works | deliberate | `[conn.c]` (the comment calls it a deviation from the RFC) |
| 26 | a negotiated Hold Time of 0 disables the Hold and KeepAlive timers | no zero check anywhere | simplification | `[conn.c]`, §5.4 |
| 27 | the KeepAlive interval is one third of the Hold Time | the configured keepalive, lowered to Hold/3 only when the Hold Time was **reduced** by negotiation and never raised | simplification | `[conn.c]`, §5.4 |
| 28 | an unexpected message in `Active` is an FSM error | `ACTIVE` has no `ERROR` transition at all | simplification (arguably a defect) | `[conn.c]`, §4.2 |
| 29 | a clean TCP close in `Established` tears the session down | only an **abort** does; a clean `Closed` indication falls through to the self-loop | simplification | `[conn.c]`, §4.2 |
| 30 | `OpenConfirm` must handle every event | it has no default transition, so an unmatched interrupt is a run-time FSM error | simplification | `[conn.c]` |
| 31 | message reception is stream-driven | the child asks TCP for **one** packet at a time | simplification | `[conn.c]` |
| 31a | a restarting speaker waits for its peers to time out its sessions | the speaker waits `MAX(failure_time + router hold time, recovery + 70 s)`; `NEED_TO_WAIT`, which the FSM's own documentation names as the dwell, is **defined and never referenced** | dead code, with the real rule elsewhere | `[bgp.c]` (state 8 exit executives; `grep NEED_TO_WAIT` finds only the definition), §3.8 |

### 18.4 Decision process

| # | RFC 4271 §9.1 | OPNET 14.5 | kind | evidence |
|---|---|---|---|---|
| 32 | the tie-break order of §9.1.2.2 | weight, degree of preference, LOCAL_PREF, locally-originated, AS-path length, ORIGIN, MED, eBGP-over-iBGP, IGP metric, router id | simplification: it is the common vendor order, with `weight` ahead of everything | `[sup.c]`, §10.1 |
| 33 | the final tie-break is the lowest peer address | the lowest advertising **BGP identifier**, then the incumbent wins | simplification | `[sup.c]` |
| 34 | `always-compare-med` and deterministic MED are configurable | neither exists; MED is compared only when the first AS of both paths is equal | deliberate | `[sup.c]` (the comment says always-compare-med is not supported) |
| 35 | degree of preference is computed from policy | initialised to 100 and never changed, so rule 1 is inert | simplification | `[sup.c]`, §14.2.4 |
| 36 | the IGP metric rule applies to any route | only when **both** advertisers are inside the local AS | simplification | `[sup.c]`, §10.5 |
| 37 | a BGP next hop should be resolved recursively for the IGP metric | the "is this a BGP route" test is written with `\|\|` and is therefore always true, so the recursion is dead code | **defect** | `[sup.c]`, §10.5 |
| 38 | confederation-external peers are eBGP peers | classified as iBGP for the eBGP-preference rule, and detected by "more than one AS-path segment" rather than by segment type | simplification | `[sup.c]`, §10.4 |
| 39 | the decision process runs over all candidates | pairwise against the incumbent only, and skipped entirely when the incumbent came from the same peer | simplification | `[sup.c]`, §9.10 |
| 40 | multipath / `maximum-paths` | one best route per prefix in the Loc-RIB; `bgp_support_route_install` exists for installing several but the decision path installs one | simplification | `[sup.c] [bgp.c]` |

### 18.5 Policy and configuration

| # | expected | OPNET 14.5 | kind | evidence |
|---|---|---|---|---|
| 41 | route maps, prefix lists and AS-path filters all apply | **exactly one kind applies**, chosen by a direction-dependent precedence | deliberate | `[sup.c]`, §13.2 |
| 42 | AS-path filters are regular expressions | one AS number with Contains / StartsWith / EndsWith | simplification | `[bgp.h]`, §13.5 |
| 43 | AS-path positional matching spans the whole path | only the **head** segment is examined, and the function returns from inside the first loop iteration | simplification (arguably a defect) | `[sup.c]`, §12.1, §13.6.1 |
| 44 | a route-map metric match supports comparisons | equality only | simplification | `[sup.c]` |
| 45 | reflected routes are not altered by policy | the comment says so but the outbound filter call is unconditional; only community stripping is actually skipped | **defect** (comment vs code) | `[sup.c]`, §11.4 |
| 46 | `allow-as-in` relaxes only the AS-path check | it disables the originator-id and cluster-list loop checks too | simplification | `[conn.c]`, §9.5 |
| 47 | peer groups | no peer-group object; inheritance only for IOS-XR-style nodes | simplification | §11.6 |
| 48 | `no synchronization` | synchronisation is always on and cannot be disabled | deliberate | `[conn.c]`, §12.2 |
| 49 | several BGP processes per node | one, enforced by `IPC_NO_MULTIPLE_PROC`, which is also why BGP cannot redistribute BGP | deliberate | `[bgp.c]`, §14.5 |
| 50 | an inbound session may be accepted from any address | only from an address already configured as a neighbour | deliberate | `[bgp.c]`, §3.6 |
| 51 | the results log limit is configurable | the read uses the configuration-limit attribute name | **defect** | `[log.c]`, §15.6 |
| 52 | `BGPC_MRAI_TIMER_FOR_IBGP` = 30 applies to iBGP | the assignment is commented out; iBGP MRAI defaults to 5 s | deliberate (the comment says tentatively disabled) | `[conn.c]`, §5.5 |
| 53 | a number-of-routes statistic | the handle exists and is never registered or written | simplification | `[bgp.h]`, §16.4 |
| 54 | graceful restart (RFC 4724) | a whole `Graceful Restart` compound exists in the attribute tree — a `Status` toggle (default **Disabled**, symbol map `Not Configured` / `Disabled` / `Enabled`) plus `Purge Time` 600, `Restart Time` 120, `Stalepath Time` 360 and `Graceful Reset` — and **no code implements any of it** | simplification | `[attr]` for the attributes (§15.1.1); the absence is **VERIFIED** by a case-insensitive grep of all five BGP sources for "graceful", whose only hit is the adverb "gracefully" in an unrelated comment about reaping a dead child process |
| 55 | route refresh (RFC 2918) | no message type, no capability, no attribute | simplification | **VERIFIED**: a case-insensitive grep of all five BGP sources for "refresh" returns zero hits in every file |
| 55a | `Disable Inherited` means "do not inherit", i.e. off | the per-family `Next Hop Self` is tested for being **non-zero**, so `Disable Inherited` (2) turns next-hop-self **ON**; the reference carries an admission next to the test that the symbol is not handled for any attribute that has it | **defect** | `[bgp.c]` (the only per-family `next_hop_self` read), §11.3 |
| 55b | a router-wide `Next Hop Self` applies to every peer that does not override it | the router-level attribute exists and is **never read**; resolution is per family, then per neighbour, then off | **defect** (the attribute has no effect) | `[bgp.c]` (a grep for `next_hop_self` over the whole model finds two reads, both per peer), §11.3, §15.1.1 |
| 55c | the `BGPC_NEXT_HOP_SELF_*` macros name the attribute's symbol values | the header defines `_DEFAULT` = 0, `_ENABLED` = 1, `_DISABLED` = 2, no line of the model uses them, and the attribute's own map is `Not Configured` = −1 / `Disabled` = 0 / `Enabled` = 1 / `Disable Inherited` = 2 — so the macro named `_DISABLED` holds the value that means `Disable Inherited` | dead code, misleading | `[bgp.h]` lines 70-72 and the attribute records of `[bgp.m]`, §11.3 |

### 18.6 What a 1:1 port should do about the defects

Rows 17, 18, 37, 45 and 51 are defects, not design choices. Our implementation should carry a single
compile-time or module-attribute switch — call it `opnet bug compat`, off by default — that selects
OPNET's arithmetic and control flow for rows 17, 18 and 37, so that a validation run against the
reference simulator matches. Rows 45 and 51 need no switch: row 45 is a comment that is wrong about
the code, and row 51 only affects a log cap.

Rows 43 and 46 change which routes are accepted, so they are protocol-visible. They belong under the
same switch, defaulting to OPNET's behaviour (not the RFC's) for as long as validation against the
reference simulator is the acceptance criterion, with the RFC behaviour available and documented.

---

## 19. How this plugs into the existing NetLab modules; missing `op_*` KPs

### 19.1 Module shape

One new module, `sim/modules/bgp`, library `netlab_bgp`, namespace `netlab::bgp`, doc
`sim/docs/bgp.md`, following the layout `sim/CONTRACT.md` mandates. It depends on the public
headers of `core`, `kernel`, `process`, `packet`, `netaddr`, `results`, `ip` and `tcp` — the first
routing protocol that needs **two** other protocol modules, because it is the only one that rides a
transport.

Two process models registered by `register_models(Network&)`:

| model name | class | spec section |
|---|---|---|
| `bgp` | `Bgp` | §3 |
| `bgp_conn` | `BgpConn` | §4 |

plus the four packet formats `bgp_open_packet`, `bgp_update_packet`, `bgp_keepalive_packet`,
`bgp_notification_packet` (§7). **No ICI formats** — BGP has none of its own (§1.2).

### 19.2 Node layout (`sim/docs/netmodel.md`)

A BGP router node carries, in addition to the `ip` / `ip_encap` / `tcp` modules the existing
modules already build:

- one processor module named `bgp`, registering itself in the process registry under
  `protocol = "bgp"`, which is the name `ip_dispatch` looks up (`ip.md`, "What the wave-4 routing
  protocols use", step 1);
- a stream pair between the `bgp` module and the `tcp` module, the same shape the `apps` module
  already uses for its TCP applications, because `TcpApi::attach()` discovers TCP through the
  registry and remembers the output stream towards it.

No link-level configuration is needed: BGP is configured per node, not per interface, which is
exactly the exception `ip.md` already records ("A missing process is a warning, except for BGP,
which is configured per node rather than per interface").

### 19.3 The `ip` module interface (`sim/docs/ip.md`)

Everything BGP needs from IP already exists in `routing_api.hpp`. The mapping:

| OPNET mechanism | our equivalent |
|---|---|
| remote interrupt from IP with code 0 / 1 to start BGP | the same wake-up; code 1 is OPNET's `IMPORT_TABLE` and must send our FSM to the `Import_rte_table` state (§3.2) |
| `ip_module_data_ptr`, `ip_rte_table_ptr` | `RouteApi::attach(node)` and the wrapped shared module data |
| `ip_module_data.as_number` | read from the IP configuration, as OPNET does — the AS number is **not** a BGP attribute (§15.1) |
| `ip_module_data.router_id` | the BGP identifier; an absent router id disables BGP (§3.2) |
| `inet_rte_num_interfaces_get`, `ip_rte_first_loopback_intf_info_get`, `inet_rte_is_local_intf_name`, `inet_rte_intf_addr_get` | `RouteApi::interfaces()` |
| `IP_CMN_RTE_TABLE_UNIQUE_ROUTE_PROTO_ID(IPC_DYN_RTE_BGP, …)` and the iBGP twin | two `RouteSpec` owners distinguished by `proto` plus `source_id`; `source_id` is the AS number, as `ip.md` already prescribes |
| `bgp_update_ip_tables(...)` with add/update/delete flags | `RouteApi::install(RouteSpec)` for add and update, `withdraw(prefix, proto, source_id)` for delete; the add/delete-versus-update decision of §9.7 is ours to make the same way (admin distance or next hop changed ⇒ withdraw then install) |
| `bgp_replacement_route_find` promoting a backup when the best route goes away | `RouteApi::set_install_hook(proto, source_id, hook)` — that is precisely what the hook is for |
| the external-route indication (`IP_RTE_IND`, ICI `ip_ext_route`, attribute `redist info`) | `RouteApi::set_redistribution_sink(proto, source_id, sink)`; each ADD / UPDATE / WITHDRAW the FIB makes becomes our `bgp_ext_rte_ind_handle` call (§14.2.3) |
| the IP observer link-state notification driving fast external fallover | `RouteApi::subscribe_events(module)` and `last_event()`; the observer codes −9001…−9004 replace `IPC_INTRPT_TYPE_LINK_FAIL` and `IPC_OBSERVER_INTRPT_LIMIT` |
| `inet_cmn_rte_table_lookup` for the next-hop reachability gate and the IGP metric | the `Fib` lookup through `RouteApi`; the metric is the entry's least cost |
| per-prefix administrative distances parsed in `Create_Connection` | the FIB already carries per-entry administrative distance; the per-prefix array is a configuration detail we can keep module-local |

Two things our `ip` module does **not** have and BGP needs:

1. **A way to ask the FIB which protocol owns an entry.** Decision step 8 needs "is the route to
   this next hop a BGP route?" (§10.5). `RouteApi` exposes install/withdraw but no owner query. Add
   a read-only accessor, e.g. `std::optional<RouteOwner> owner_of(prefix)` or expose it on the
   lookup result. (Note OPNET's own use of it is dead code — row 37 of §18 — but we need the query
   to implement the intended behaviour behind the compatibility switch.)
2. **A recursive-resolution-free "least cost to this address" query.** The FIB already does
   recursive resolution with a 15-step limit; the IGP-metric rule wants the cost of the covering
   entry, not the resolved path. Either expose the entry's own least cost, or state in `bgp.md`
   that we use the resolved cost and accept the difference.

Both are small additions to `routing_api.hpp`, and both are the `ip` module's to make.

### 19.4 The `tcp` module interface (`sim/docs/tcp.md`)

`netlab::tcp::TcpApi` already covers the whole surface BGP uses. The mapping:

| OPNET call | `TcpApi` |
|---|---|
| `tcp_app_register(objid)` | `TcpApi::attach()` |
| `tcp_connection_open_with_options(..., TCPC_COMMAND_OPEN_PASSIVE, {local_port = 179})` | `open(false, {.local_port = 179})` |
| `tcp_connection_open_with_options_core(..., 179, TCPC_COMMAND_OPEN_ACTIVE, {local_addr = update source}, routing_instance)` | `open(true, {.rem_port = 179, .rem_addr = peer, .local_addr = update_source, .routing_instance = ri})` |
| `tcp_receive_command_send(h, 1)` | `receive(conn, 1)` |
| `tcp_data_send(h, pk)` | `send(conn, pk)` |
| `tcp_connection_close(h)` | `close(conn)` |
| the status/connection-id ICI fields | `Connection.conn_id` from `open`, and the indication ICI fields the module already defines |

What is missing:

1. **`TCPC_BGP_RESERVED_PORT` = 179 is not in `netlab::tcp::constants`.** Add it (verified value,
   §6).
2. **The indication ICI must expose both spellings of the connection-id field** if we want traces
   to read like the reference's (`"conn_id"` on data and status indications, `"conn id"` on the
   open indication — §6.2). Internally one field is enough; this is cosmetic and belongs in
   `bgp.md` as a note, not in `tcp`.
3. **The passive-open re-arm pattern.** `TcpApi::open(false, …)` must be callable again
   immediately after an inbound connection is accepted, at the same simulated time, from a
   procedure callback (§6.1). I believe it already is, but it is **UNVERIFIED** — I read
   `api.hpp` only, not `api.cpp`, so the single-outstanding-passive-open behaviour must be checked
   before the module is written.
4. **An accept/reject hand-back on the open indication.** OPNET writes `"accept status"` into the
   *installed* ICI so the decision travels back synchronously (§3.6). The `tcp` module already has
   `ici_reply_int` for exactly this idiom, so the mechanism exists; what must be confirmed is that
   TCP's open indication is delivered as a **forced** interrupt with a writable ICI. Also
   **UNVERIFIED** for the same reason.

### 19.5 The `process` module and the missing `op_*` KPs

Checked against `sim/docs/process-kp-coverage.md`. A sorted-unique grep of `\bop_[a-z0-9_]*` over
`bgp/*.c` and `include/bgp*.h` yields 83 identifiers, two of which are not procedures
(`op_runsim`, which appears only inside the generated file-header string, and the `op_sv_ptr`
state-variable macro), so BGP uses **81** distinct `op_*` procedures. All but the following are
already **implemented** or **adapted**:

| procedure | current status | what BGP needs it for | severity |
|---|---|---|---|
| `op_stat_rename` | unimplemented | **required.** The four per-message-type statistics are registered under two shared names with indices 0–3 and then renamed (§16.1). Without it our statistic names cannot match the reference at all | blocking |
| `op_prg_gdf_read` | unimplemented | reading an external-AS route file (§14.3). Needed only for stub-AS scenarios | needed for §14.3 |
| `op_prg_log_handle_severity_set` | unimplemented | the configuration-error handle is explicitly raised to error severity (§17.1) | low, cosmetic |
| `op_prg_log_entry_write_options` | unimplemented | the one summary log entry written with NO_EVENT/NO_TIME/NO_NODE (§17.1) | low |
| `op_pk_format_print_proc_set` | unimplemented | BGP installs a print procedure so an UPDATE's structure fields are readable in a packet dump | low, debug only |
| `op_prg_pmo_alloc` / `op_prg_pmo_define` | unimplemented | OPNET allocates route entries from a pooled-memory object (`bgp_rte_entry_pmh`) | not needed: a C++ allocator or `std::deque` arena is equivalent and the pool is not observable |
| `prg_cmo_define` / `prg_cmo_alloc` | unimplemented | the AS-path value arrays come from a chunked-memory object (`bgp_as_path_list_cmh`). Note the names carry **no** `op_` prefix — they are `prg_cmo_*`, which is why they do not appear in the `op_*` count above — and nothing in BGP calls a `cmo` *dealloc* at all; the arrays are released with `op_prg_mem_free` | not needed: same reasoning |

So the **one blocking gap is `op_stat_rename`**, and the one that gates a named feature is
`op_prg_gdf_read`. Both are small. **Status after the implementation pass:** `op_stat_rename` is
implemented (`fix(process)`, see `sim/docs/process-kp-coverage.md`) as a display-name rename that
keeps the registration name as the series key; `op_prg_gdf_read` is still unimplemented, so an
external-AS stub's route file arrives through the module's configuration seam instead. I recommend the `process` module implement
`op_stat_rename(Stathandle, name)` as a rename of the registered statistic's display name in the
`results` module's registry, keeping the registration name as the series key so that an
already-written series is not orphaned.

Two further things BGP needs that are not `op_*` procedures:

1. **A prefix-keyed binary hash.** The MRAI delay store is a `PrgT_Bin_Hash_Table` keyed by raw
   prefix bytes, with per-family key lengths of 8 / 16 / 16 bytes (§2.8, §5.5). `netaddr` already
   has `Ipv4PrefixTable`; a deterministic ordered map keyed by (family, address, mask) is enough,
   and it **must** be ordered, because the MRAI expiry callback iterates it and the order can
   reach a result. A `std::map` or a sorted vector, never `unordered_map` — `sim/CONTRACT.md`
   forbids it.
2. **`oms_routing_convergence`.** The convergence statistics (§16.3) are produced by a shared OPNET
   package that OSPF uses too. Whatever `spec-ospf.md` decided for it applies unchanged here; BGP
   only needs to trigger it on every Loc-RIB mutation and to hand it the two name sets of §16.3.

### 19.6 Determinism obligations specific to BGP

`sim/CONTRACT.md` requires bit-identical results for any thread count. The BGP-specific hazards:

1. **The RIB route lists are prefix-sorted arrays** (§9.2) and the initial table dump walks one
   **backwards** (§7.4.1). Both must be reproduced exactly, or the UPDATE order and therefore the
   peers' decision outcomes change.
2. **The connection list order** decides which duplicate connection `bgp_duplicate_connection_find`
   returns and the order in which `bgp_new_routes_propagate` visits peers. It must be the
   configuration order, stably.
3. **KeepAlive jitter** is `1 − U(0, 0.25)` and **MRAI jitter** is `+U(0, 0.001)` (§5, §5.5). Both
   must draw from the owning process's own RNG stream, in the same order, so that the draw sequence
   does not depend on which thread ran.
4. **`bgp_replacement_route_find` scans every connection's Adj-RIB-In** (§9.11); the scan order is
   the connection-list order and must be fixed.
5. The MRAI hash must be iterated in a defined order (§19.5).

### 19.7 Suggested file layout

```
sim/modules/bgp/
  include/netlab/bgp/
    constants.hpp   // §2: interrupt codes, sentinels, communities, bit sizes
    formats.hpp     // §7: the four packet formats, field names, SendFields helpers
    attrs.hpp       // §8: PathAttrs, PathSegment, CommunitySet, and their size accounting
    rib.hpp         // §9: RteEntry, RteTable, the prefix-sorted list, find/insert/replace
    decision.hpp    // §10: best_of(), first_as(), neighbor_type(), igp_metric()
    policy.hpp      // §13: the one filter entry point plus the match/set callbacks
    config.hpp      // §15: the attribute tree as plain structs, apply/read like ip/config.hpp
    stats.hpp       // §16: the statistic names, indices and the rename table
    bgp.hpp         // the Bgp speaker process model
    conn.hpp        // the BgpConn per-peer process model
  src/   ... one .cpp per header
  tests/ ... per §20
```

`decision.hpp` and `rib.hpp` are deliberately free functions over plain data, not processes, which
mirrors how OPNET keeps them in `bgp_support.ex.c` and lets the acceptance tests of §20 drive them
without building a network — the same choice `sim/docs/ip.md` records for the forwarding pipeline.

---

## 20. Acceptance tests

Each test states the expected number, not a direction. Numbers derived by arithmetic from verified
constants are marked **(computed)** and the arithmetic is shown so a reviewer can check it without
the reference simulator. Numbers that can only come from a run are marked **(reference)** and must
be captured from the real simulator before the test is written; until then the test should assert
the computed part only.

### 20.1 Structure

1. **Speaker FSM shape.** The `bgp` model has exactly **12** states and exactly **25** transitions.
   Per state: Init 3, Init_too 3, Create_Connection 1, Active 7, Receive 3, Data Arrival 1,
   Update Message 1, Open Indication 1, Open Confirm 1, Node failure 2, Import_rte_table 1,
   Disabled 1. **(computed from §3.2)**
2. **Per-peer FSM shape.** The `bgp_conn` model has exactly **7** states and exactly **17**
   transitions: Init 1, IDLE 2, CONNECT 4, ACTIVE 3, OPEN_SENT 3, OPEN_CONFIRM 2, ESTABLISHED 2.
   **(computed from §4.2)**
3. **State enum values.** `Idle`=0, `Connect`=1, `Active`=2, `OpenSent`=3, `OpenConfirm`=4,
   `Established`=5, and the printable names are `"IDLE"`, `"CONNECT"`, `"ACTIVE"`,
   `"OPEN SENT"`, `"OPEN CONFIRM"`, `"ESTABLISHED"` — six strings, two of which contain a space.
   **(computed from §2.5)**
4. **Condition coverage.** The per-peer FSM tests exactly **11** distinct condition expressions
   (`RESTART||RECOVERY`, `TCP_CONN_FAILURE`, `TCP_CONN_ESTABLISHED`, `CONNECT_RETRY_TIMER_EXPIRY`,
   `ERROR||MAX_RETRY_COUNT_REACHED`, `ERROR||TCP_ABORT`, `KEEP_ALIVE`, `OPEN`, `ERROR`,
   `NODE_FAILURE`, `default`), and `UPDATE`, `ACCEPTABILITY_FAILURE` and `OPEN_ACCEPTABLE` appear
   in **0** transitions. **(computed from §4.1)**

### 20.2 Packet sizes

5. **KEEPALIVE total size = 152 bits (19 octets).** 128 + 16 + 8. **(computed from §7.2)**
6. **OPEN total size = 232 bits (29 octets).** 128 + 16 + 8 + 16 + 16 + 16 + 32 + 0 + 0.
   **(computed from §7.3)**
7. **NOTIFICATION total size = 320 bits (40 octets), always.** 128 + 16 + 8 + 8 + 8 + 152.
   **(computed from §7.5)**
8. **UPDATE fixed part = 184 bits (23 octets).** 128 + 16 + 8 + 16 + 0 + 16 + 0 + 0.
   **(computed from §7.4)**
9. **A locally originated /24 advertised to an eBGP peer = 384 bits (48 octets).** Take a
   `network`-statement route with no matching FIB entry, so MED = 0 and the peer id is −1 (which
   means export step 6 does **not** reset the MED). Bulk = NLRI (8 + 8·⌈24/8⌉ = 32) + ORIGIN
   (16+8+32 = 56) + NEXT_HOP (56) + AS_PATH header (16+8 = 24) + one segment header (8+8 = 16) +
   one AS number (16) = 200; total 184 + 200 = 384.

   **This is the test that pins the row-17 defect.** Export step 11 sets LOCAL_PREF to −1 for an
   eBGP peer, so the LOCAL_PREF term is not charged — and because the MED term is guarded by
   `local_pref != -1` instead of by `multi_exit_disc != -1`, the MED that the route really does
   carry is not charged either. With the compatibility switch **off**, i.e. with the MED term
   guarded by the MED, the same UPDATE is 184 + 200 + 56 = **440 bits (55 octets)**.
   **(computed from §7.4.2, §11.2 steps 6 and 11, §14.1)**
10. **The same /24 advertised to an iBGP peer = 496 bits (62 octets).** LOCAL_PREF is set (100) and
    MED is set (0), so LOCAL_PREF (56) and MED (56) are both charged: bulk = 200 + 112 = 312; total
    184 + 312 = 496. Note the row-17 defect makes **no** difference here, because both the defective
    guard (LOCAL_PREF set) and the intended guard (MED set) are true — so this test must assert 496
    with the compatibility switch in either position, and it is test 9, not this one, that
    distinguishes them. **(computed from §7.4.2)**
11. **A withdrawal-only UPDATE for one /24 = 216 bits (27 octets).** Path attributes are absent, so
    bulk = 32. **(computed from §7.4.2)**
12. **Prefix padding.** `prefix_list_bits` for a /1 is 16 bits, for an /8 is 16, for a /9 is 24,
    for a /24 is 32, for a /25 is 40, for a /32 is 40. (8 + 8·⌈len/8⌉.)
    **(computed from §7.4.2)**
13. **Wire type codes.** OPEN writes 1, UPDATE writes 3, KEEPALIVE writes 2, NOTIFICATION writes 4
    into the 8-bit `Type` field. **(computed from §7.1)**

### 20.3 Timers

14. **Initial Hold timer = 240.0 s exactly**, armed on entry to `OPEN_SENT`, regardless of
    configuration and regardless of simulation-efficiency mode. **(computed from §4.10)**
15. **Hold-time negotiation, peer lower.** Local hold 180 (the default), peer advertises 90 ⇒
    negotiated hold = 90, keepalive = min(90/3, 60) = **30**. **(computed from §5.4, §15.1)**
16. **Hold-time negotiation, peer higher.** Local hold 180, peer advertises 240 ⇒ negotiated hold
    stays **180** and keepalive stays **60** (the branch is not taken because the minimum equals the
    old value). **(computed from §5.4)**
17. **Hold-time negotiation, peer equal.** Peer advertises 180 ⇒ the function returns immediately,
    **no** log message is written and keepalive stays 60. **(computed from §5.4)**
18. **KeepAlive jitter bound.** Over 10 000 KeepAlive schedules with keepalive = 60, every interval
    lies in **(45.0, 60.0]** — the open end is at 45, not at 60, because `op_dist_uniform` draws from a
    half-open interval that includes 0 — and the sample mean is 52.5 ± 0.5 (the multiplier is 1 − U(0, 0.25), mean
    0.875; 60 × 0.875 = 52.5). **(computed from §5)**
19. **Connect-retry give-up.** With ConnectRetry = 120 s and a peer that never answers, the child
    issues exactly **4** active opens and then reaches `IDLE`, because `MAX_RETRY_COUNT_REACHED`
    becomes true when the counter exceeds 3, and exactly **1** "max connect retry count reached"
    log entry is written. Two corrections the `bgp` module made to this test:
    - the four opens are spaced by the ConnectRetry period **plus the transport's own give-up
      time**, because the transport reports an abort that moves the FSM `CONNECT → ACTIVE` before
      the ConnectRetry timer would. Only a transport that never answers at all gives the
      t, t+120, t+240, t+360 / `IDLE` at t+480 timing the original draft asserted;
    - the error code recorded is **`Tcp_Abort` (6), not `Max_Retries` (5)**, and the Restart timer
      *is* armed, so the connection leaves `IDLE` 60 s later and the cycle repeats (§4.4's
      correction).
    **(computed from §2.2, §4.1, §4.4, §4.6)**
20. **Restart timer.** A session torn down by hold-timer expiry on the side that did the active open
    re-enters `CONNECT` exactly **60.0 s** later; the side that did not actively open never
    restarts on its own. **(computed from §4.4, §5)**
21. **MRAI defaults.** With no MRAI attribute configured, an eBGP peer's MRAI is **30.0 s** and an
    iBGP peer's is **5.0 s**. **(computed from §5.5)**
22. **MRAI first advertisement.** The first advertisement of a prefix to a peer is sent with **0**
    delay; a second change to the same prefix 1 s later is delayed and is sent at
    30.0 + U(0, 0.001) s after the first, i.e. in [30.0, 30.001). A third change arriving before
    that expiry replaces the queued route, so exactly **2** UPDATEs are sent for that prefix, not 3.
    **(computed from §5.5.1)**
23. **Simulation-efficiency mode.** With the efficiency flag on, a 600 s run of an established
    session produces **0** KEEPALIVE messages and **0** hold-timer expiries, and the periodic scan
    is never scheduled; the initial 240 s Hold timer is still armed exactly once per session.
    **(computed from §5.3, §12.4)**

### 20.4 Session establishment

24. **Two routers, both configured, default Start Time.** Both ends do an active open at t = 70 s
    and both listen on port 179, so a collision always occurs. After convergence exactly **one**
    session is in `ESTABLISHED`; the surviving connection is the one whose `locally_initiated` flag
    belongs to the router with the **numerically larger** BGP identifier. **Correction (`bgp`
    module, observed on both FSMs over the real transport): two NOTIFICATIONs with error code 8
    (`Cease`) are sent, one by each end, not one.** Both nodes resolve their own duplicate pair
    independently and both pick the *same* connection to close — the one the router with the
    smaller identifier opened, because §3.5's comparison is `dup.neighbor_bgp_id > my_bgp_id` —
    so each end's child sends a Cease on it. **(computed from §3.5, §3.6, §15.1)**
25. **Inbound session from an unconfigured address is rejected.** TCP's open indication is answered
    with `TCPC_IND_CONNXN_REJECT`, **0** `bgp_conn` processes are created, and exactly **1**
    "unmatched connection request" warning is logged. **(computed from §3.6)**
26. **AS mismatch.** Configure the peer's remote AS as 200 while the peer announces 300: the session
    reaches `OPEN_SENT`, sends exactly **1** NOTIFICATION with error code **8** (not 1, not 2),
    writes exactly **1** AS-mismatch log entry, and ends in `IDLE`. The `Error Subcode` field of
    that NOTIFICATION is **0**. The teardown falls through to §4.4's catch-all branch, which
    records `Cease`, so the speaker then **reaps the child and removes the connection record**
    (§3.7's correction): an AS mismatch is terminal, and the connection list is empty afterwards.
    **(computed from §3.7, §4.4, §4.11, §7.5.1)**
27. **Unconfigured peer AS is learned.** With the peer's remote AS left `Not Configured` and the
    local node not in a confederation, the OPEN is sent on entry to `OPEN_SENT` (**1** OPEN before
    the peer's OPEN arrives) and the connection type is recomputed once the peer's OPEN is read.
    With the local node **in** a confederation, **0** OPENs are sent on entry and exactly **1** is
    sent from the exit executives after the peer's OPEN. **(computed from §4.10, §4.11)**
28. **Message counts to bring up one session with N prefixes in the Loc-RIB.** Each side sends
    1 OPEN, 1 KEEPALIVE (on entering `OPEN_CONFIRM`) and then **N** UPDATEs — one per prefix,
    because an UPDATE carries at most one NLRI. For N = 10 that is 1 + 1 + 10 = **12** messages per
    side before the first keepalive interval elapses. **(computed from §4.12, §4.14, §7.4.1)**
29. **Initial-dump ordering.** The Loc-RIB is walked from the last entry to the first, so with
    prefixes 10.0.0.0/8, 10.0.1.0/24 and 192.168.0.0/16 held in prefix-sorted order, the UPDATEs
    leave in the reverse of that order. The test asserts the exact emission sequence.
    **(computed from §7.4.1, §9.2)**

### 20.5 Decision process

30. **Rule order, one test per rule, 10 tests.** For each of the ten steps of §10.1 build two route
    entries that are equal in every earlier step and differ only in that step, and assert the
    comparator returns the expected index. Expected results: weight higher wins; degree of
    preference higher wins; LOCAL_PREF higher wins; the locally originated route (NEXT_HOP
    0.0.0.0) wins; shorter `as_path_length` wins; lower `origin` ordinal wins; lower MED wins **only
    when the first AS of both paths is equal**; the `Ebgp` advertiser wins **only when the two
    advertising AS numbers differ**; the lower IGP metric wins **only when both advertisers are in
    the local AS and the next hops differ**; the lower advertising BGP identifier wins; and with
    everything equal the function returns **1**. **(computed from §10)**
31. **MED is not compared across ASes.** Two routes with MEDs 10 and 50 whose first path ASes are
    65001 and 65002 must tie-break on a **later** rule, not on MED. With both first ASes 65001 the
    MED decides. **(computed from §10.3)**
32. **Two locally originated routes compare MEDs.** Both have an empty head AS segment, so both
    report first AS = 0 and their MEDs **are** compared. **(computed from §10.3)**
33. **Degree of preference is inert.** No configuration path sets `degree_of_preference` to anything
    other than 100, so in a stock configuration rule 1 never decides. The test asserts that every
    route entry created by any of the three origination paths and by the import path has
    `degree_of_preference == 100`. **(computed from §14.2.4)**
34. **Locally originated routes carry weight 32768.** A `network`-statement route and a
    redistributed route both have weight **32768**; a route received from a peer with no configured
    weight has the peer's configured weight. A peer configured with weight 32768 ties at rule 0 and
    the decision falls through to rule 1. **(computed from §14.2.4, §9.6)**
35. **Same-peer replacement skips the comparator.** A peer re-advertises a prefix with a strictly
    worse LOCAL_PREF; the Loc-RIB entry is **replaced** and the comparator is called **0** times.
    **(computed from §9.10)**
36. **Next-hop gate.** A route whose NEXT_HOP has no covering entry in the FIB is rejected, so the
    Loc-RIB has **0** entries for that prefix and the comparator is called **0** times. After a
    static route to the next hop is installed and the route is re-advertised, the Loc-RIB has
    **1** entry. **(computed from §9.9)**

### 20.6 Attributes and loop prevention

37. **AS-path prepend and length.** Advertising a locally originated route (whose path is the one
    empty `As_Sequence` segment that `bgp_support_default_path_attrs_create` makes) to an eBGP peer
    in AS 65001 yields **one** segment — that same `As_Sequence`, now of length 1 containing
    65001 — and `as_path_length` = 1.

    Advertising the same route to a `Confed_Ebgp` peer yields **two** segments, not one: the
    original `As_Sequence` of length **0** is left in place and a new `As_Confed_Sequence` of
    length 1 is appended after it, with `as_path_length` = **0**. The test must assert the segment
    *count* as well as the contents, because that count is what decision step 7 keys off (§10.4)
    and because the empty leading segment is what makes `first_as` return 0 for the route (§10.3).
    **(computed from §8.2, §10.3, §10.4, §11.2 step 11)**
38. **Confederation exit.** A route whose path is an empty `As_Sequence` followed by one
    `As_Confed_Sequence` of two member ASes, advertised to a true eBGP peer by a router with
    confederation id 100, leaves with **0** confederation segments and exactly **one**
    `As_Sequence` whose first element is 100 — the confed segment is removed and the confederation
    id is prepended into the surviving empty sequence, so the segment count drops from 2 to 1 and
    the route is classified `Ebgp` by step 7 at the receiver. **(computed from §8.7, §10.4, §11.2)**
39. **LOCAL_PREF does not cross an AS.** A route with LOCAL_PREF 300 advertised to an eBGP peer
    leaves with LOCAL_PREF unset (−1) and is received by the peer with LOCAL_PREF **100**.
    Advertised to a `Confed_Ebgp` peer it leaves with LOCAL_PREF **300**.
    **(computed from §8.4, §11.2 step 11)**
40. **MED reset on eBGP.** A route learned from peer id 0 with MED 50, advertised to an eBGP peer,
    leaves with MED unset. The same route advertised to an iBGP peer keeps MED 50. A
    `network`-statement route (peer id −1) keeps its MED even towards an eBGP peer.
    **(computed from §11.2 step 6)**
41. **AS-path loop check.** A route whose path contains the local AS is dropped, the whole UPDATE's
    NLRI is discarded, and if the peer had previously advertised the same prefix it is added to the
    withdrawal list — so the Loc-RIB entry count for that prefix goes from 1 to **0**.
    **(computed from §9.4, §9.5)**
42. **`allow-as-in` disables all four checks.** With the flag set, a route whose path contains the
    local AS **and** whose ORIGINATOR_ID equals our BGP identifier **and** whose CLUSTER_LIST
    contains our cluster id is accepted. **(computed from §9.5)**
43. **Own-interface updates are ignored.** A peer advertising, then withdrawing, a /32 host route
    for one of our own interface addresses causes **0** Loc-RIB changes and **0** withdrawals.
    **(computed from §9.4)**
44. **AS-path positional match reads only the head segment.** For a path whose head segment is an
    `As_Sequence` of [65002, 65001] and whose second segment is an `As_Confed_Sequence` of [65010],
    `StartsWith 65002` matches, `EndsWith 65001` matches, `EndsWith 65010` does **not** match, and
    `Contains 65010` **does** match. **(computed from §12.1)**

### 20.7 Route reflection and confederations

45. **No reflection without a cluster id.** An iBGP-learned route offered to another iBGP peer on a
    router with no cluster id produces **0** UPDATEs. **(computed from §11.2 step 2)**
46. **Reflector, client to non-client.** The route leaves with ORIGINATOR_ID set to the reflector's
    BGP identifier and the cluster list grown by exactly **1** entry (the local cluster id at the
    front). **(computed from §11.2 step 7)**
47. **Reflector, client to client with reflection disabled.** **0** UPDATEs.
    With client-to-client reflection enabled, **1** UPDATE, whose cluster list is **unchanged** and
    whose ORIGINATOR_ID is set. **(computed from §11.2 steps 2, 7)**
48. **Reflector, non-client to non-client.** **0** UPDATEs. **(computed from §11.2 step 2)**
49. **Reflected routes keep their next hop.** With next-hop-self enabled on the outgoing iBGP peer,
    a reflected route leaves with the **original** NEXT_HOP, while a non-reflected iBGP
    advertisement leaves with the update-source address. **(computed from §11.2 step 8)**
50. **Cluster attributes are stripped towards eBGP.** A route carrying ORIGINATOR_ID and a
    two-entry CLUSTER_LIST, advertised to an eBGP peer by a router that is **not** a reflector,
    leaves with ORIGINATOR_ID 0.0.0.0 and **0** cluster-list entries.
    **(computed from §8.6, §11.2 step 11)**

### 20.8 Policy

51. **One filter kind wins, inbound.** Configure both an inbound route map that permits and an
    inbound prefix list that denies: the route is **accepted**, because the route map outranks the
    prefix list inbound and the chain is `else if`. **(computed from §13.2)**
52. **One filter kind wins, outbound.** Configure both an outbound route map that permits and an
    outbound prefix list that denies: the route is **rejected**, because outbound the prefix list
    comes first. **(computed from §13.2)**
53. **Well-known communities.** A route carrying NO_ADVERTISE produces **0** UPDATEs to any peer; a
    route carrying NO_EXPORT produces 0 UPDATEs to an `Ebgp` peer and 1 to an `Ibgp` peer; a route
    carrying NO_EXPORT_SUBCONFED produces 0 to `Ebgp` and 0 to `Confed_Ebgp` and 1 to `Ibgp`. Each
    suppression **does** increment `BGP.Policy Discards` by one sample of 1.0 (plus its paired
    zero), because the community check and a filter rejection are indistinguishable to the caller.
    **(computed from §13.1, §13.8)**
54. **Policy discards counter.** One route rejected by an inbound route map and one by an outbound
    route map produce exactly **2** samples of 1.0 on `BGP.Policy Discards` (plus the 2 paired
    zeroes, so 4 writes). **(computed from §13.8, §16.5)**
55. **Match on the original, set on the copy.** A route map whose single entry matches MED == 50 and
    sets MED = 10 matches and produces a route with MED 10; a second route map entry in the same
    list that matches MED == 10 does **not** match, because matching reads the unmodified route.
    **(computed from §13.3)**
56. **Communities are stripped unless sent.** With send-community off for both kinds, a route whose
    community set holds one standard and one extended community leaves with **0** communities; with
    "Standard" selected it leaves with **1** (the standard one); with "Both" it leaves with **2**.
    **(computed from §11.2 step 10)**

### 20.9 Redistribution and network statements

57. **`network`-statement MED.** With a matching IP route of cost 7 in the FIB, the resulting
    Loc-RIB entry has ORIGIN `Igp` (0), MED **7**, LOCAL_PREF 100, NEXT_HOP 0.0.0.0, peer id
    **−1**, admin **0** and weight 32768. Without a matching IP route, MED is **0**.
    **(computed from §14.1, §8.3)**
58. **`network` beats redistribution.** The same prefix configured both as a `network` statement and
    reachable by redistribution ends up in the Loc-RIB exactly once, with peer id **−1**.
    **(computed from §14.1)**
59. **Redistributed route origin.** A non-VRF redistributed route has ORIGIN `Incomplete` (**2**),
    peer id **−2** and admin = the iBGP administrative distance (**200** by default). A VRF
    redistributed route has ORIGIN `Igp` (**0**), LOCAL_PREF 100 and MED 0.
    **(computed from §14.2.3, §15.2)**
60. **BGP never redistributes BGP, and most protocols are not redistributable at all.** With
    `Redistribution` enabled wherever the attribute exists, the number of redistribution sources
    registered is at most **9** — `Directly Connected`, `Static`, `OSPF`, `EIGRP`, `IGRP`, `IS-IS`,
    `RIP`, `RIPng` and the attribute-free `CUSTOM` entry — not `IPC_DYN_RTE_NUM − 1`. `BGP` is
    skipped by an explicit case and every other `IPC_DYN_RTE_*` value by the switch's `default`.
    For IPv4 the count drops to 8 (RIPng excluded) and for IPv6 to 5 (RIP, EIGRP, IGRP and CUSTOM
    excluded). **(computed from §14.2.1)**
61. **Administrative distances.** An eBGP-learned route installs into the FIB with distance **20**
    and an iBGP-learned route with distance **200**. **(computed from §15.2, §9.7)**
62. **Add versus delete-then-add.** Replacing a Loc-RIB entry with one that has the same admin
    distance and the same next hop produces **1** FIB update and **0** withdrawals; changing the
    next hop produces **1** withdrawal followed by **1** install. **(computed from §9.7)**

### 20.10 Teardown

63. **Hold-timer expiry.** Stop the peer's keepalives on an established session with a negotiated
    hold time of 90 s: exactly **1** NOTIFICATION with error code **3** is sent at 90 s after the
    last message, every route learned on that session is withdrawn from the Loc-RIB, and
    `conn.error_code` is `Hold_Time_Expiry` (3). **(computed from §4.4)**
64. **Fast external fallover.** Failing the link to an eBGP peer with fallover enabled produces
    **0** NOTIFICATIONs, sets `conn.error_code` to `Fast_Fallover` (7), withdraws the session's
    routes, and the session reaches `IDLE`. **(computed from §4.4, §12.5)**
65. **TCP abort.** An abort on an established session sets `conn.error_code` to `Tcp_Abort` (6),
    sends **0** NOTIFICATIONs and arms the restart timer only on the side that actively opened.
    **(computed from §4.4)**
66. **Collision close.** The connection closed by collision resolution sets `conn.error_code` to
    `Cease` (8) and does **not** arm the restart timer, so that connection never retries on its own.
    **(computed from §4.4)**
67. **Half-closed TCP.** Delivering a BGP message for a connection id the speaker no longer knows
    destroys the packet, produces **0** fatal errors and leaves every statistic unchanged.
    **(computed from §6.5)**
68. **Replacement route after withdrawal.** Two peers advertise the same prefix; the better one's
    session drops. The Loc-RIB entry for that prefix is **replaced** (not removed), the surviving
    peer's route is installed into the FIB, and exactly **1** UPDATE advertising the replacement is
    sent to each remaining peer. **(computed from §9.11)**

### 20.11 Statistics and determinism

69. **Statistic names and indices.** The module registers exactly **11** local statistics and
    **2** global ones, with the names, indices and post-rename display names of §16.1 and §16.2 —
    asserted as a literal table. No statistic reports a route count. **(computed from §16)**
70. **The 1-then-0 pulse.** Sending one KEEPALIVE produces, at one simulated time, 2 samples on
    `BGP.Traffic Sent (bits/sec)` (152 then 0), 2 on index 0 of `BGP.Traffic Sent (packets/sec)`
    (1 then 0), 2 on index 3 (1 then 0) and 2 on the global bits statistic — **8** samples in all,
    and **0** samples on the updates and notifications indices.
    **(computed from §16.1, §16.5)**
71. **OPEN has no per-type statistic.** Sending one OPEN produces samples on the totals and on the
    global statistic only: **6** samples, and **0** on indices 1, 2 and 3.
    **(computed from §16.1)**
72. **Convergence triggers.** A run that inserts 5 routes into the Loc-RIB and deletes 2, with the
    periodic scan disabled (simulation-efficiency mode on, §12.4) so the fourth trigger site cannot
    fire, produces exactly **7** convergence events, and **0** are fired by Adj-RIB-In or
    Adj-RIB-Out changes. Replacing a Loc-RIB entry fires **1**, not 2, because the replace helper
    triggers only on its internal delete. **(computed from §9.8)**
73. **Determinism.** A 10-router, 4-AS scenario with route reflection, one confederation and
    inbound and outbound policies produces a byte-identical digest of every statistic sample, every
    Loc-RIB state and every message emission time for 1, 2 and 4 partitions × 1, 2, 4 and 8 threads
    — 12 runs, one digest. **(required by `sim/CONTRACT.md`)**
74. **Seed independence of structure.** Changing the seed changes KeepAlive and MRAI timing but not
    the final Loc-RIB of any router in a converged scenario: the 10-router digest of final Loc-RIB
    contents is identical across 20 seeds. **(computed from §5, §5.5 — jitter affects only timing)**

### 20.12 Reference comparison

75. **Against the real simulator.** Four scenarios, 20 seeds each, aggregate statistics only, as
    `sim/HANDOFF.md` prescribes: (a) two routers, one eBGP session, 10 prefixes; (b) three routers
    in one AS with a route reflector and one client; (c) two ASes of two routers each with
    next-hop-self and an outbound prefix list; (d) a confederation of two member ASes peering with
    one external AS. Compared quantities: the number of UPDATEs sent per router, the final Loc-RIB
    size per router, `BGP.Traffic Sent (bits/sec)` time-average, and the convergence duration.
    **(reference)** — these are the numbers to capture, and the four scenarios are the ones to build
    first inside the reference simulator.

### 20.13 Export batching

76. **Withdrawals ride on the first UPDATE of a batch.** A batch of 3 new Adj-RIB-Out routes and 2
    withdrawals produces exactly **3** UPDATEs: the first carries 2 withdrawn prefixes and 1 NLRI
    prefix, the second and third carry 1 NLRI prefix and **0** withdrawn prefixes each.
    **(computed from §9.12)**
77. **A withdrawal with no new routes is one attribute-free UPDATE.** A batch of 0 new routes and 2
    withdrawals produces exactly **1** UPDATE whose path-attribute field is unset and whose total
    size is 184 + 2 × 32 = **248 bits (31 octets)** for two /24s.
    **(computed from §7.4.2, §9.12)**

---

## 21. What I could not verify, and why

Everything in this list is either an inference, a gap in what I read, or a question that only a run
of the reference simulator can answer. Nothing here should be implemented from this document
without first closing the gap.

### 21.1 Not read at all

1. **`bgp.pr.c` and `bgp_conn.pr.c` function blocks were read selectively.** I read both header
   blocks and both FSM blocks in full, plus the ~40 functions cited by name in this document. The
   two files together are ~480 KB; functions I did **not** read include
   `bgp_sv_init` beyond its statistics and list initialisation, `bgp_ip_routing_info_init`,
   `bgp_neighbor_processes_create` beyond the timer/route-file/AS-override/update-source block,
   `bgp_nbr_addr_family_params_read` beyond its first ~120 lines, `bgp_ptc_mem_create`,
   `bgp_ptc_mem_destroy`, `bgp_policy_info_base_destroy`, `bgp_neighbor_policy_info_read`,
   `bgp_neighbor_policy_info_copy`, `bgp_neighbor_connection_close`, `bgp_node_recovery_handle`,
   `bgp_fast_fail_notify`, `bgp_rte_table_to_ot_export`, `bgp_new_rte_at_vpn_pe_process`,
   `bgp_prefix_list_ipv4_to_vpnv4_convert`, `bgp_addr_family_params_objid_get`,
   `bgp_nbr_session_attribute_get`, `bgp_nlri_for_addr_family_read` beyond the per-row body,
   `bgp_external_networks_read`'s VRF path (a TODO in the model), `bgp_conn_default_route_advertise`,
   `bgp_conn_route_file_line_parse`, `bgp_conn_remove_local_intf_updates` beyond its first lines,
   `bgp_conn_previously_advertised_route_check`, and `bgp_conn_local_interface_address_find` beyond
   its update-source short-circuit.
2. **`bgp_support.ex.c` (276 KB) was read as cited.** The functions I read in full are listed in
   the body. I did **not** read `bgp_support_package_init`, the print routines, the copy/destroy
   family, `bgp_support_route_install`'s body, `bgp_support_string_decompose`,
   `bgp_support_as_path_prepend`, `bgp_support_rte_entry_as_override`,
   `bgp_support_specific_communities_remove`, `bgp_support_community_*` bodies,
   `bgp_support_rte_entry_access`, `bgp_support_periodic_scan`, `bgp_support_mrai_delayed_process`
   past its first 60 lines, `bgp_update_ip_tables`, the whole MP-BGP/VPNv4 family, and
   `bgp_vrf_import_policy_apply` / `bgp_vrf_export_policy_apply`.
3. **`bgp_ot_support.ex.c` (25 KB) was not read**, only its header. The format of the exported
   routing-table report is therefore unknown to me.
4. **`bgp_notif_log_support.ex.c` (61 KB) was read only around the handle initialisation and the
   deferred-logging prototype.** The exact text of every log message is deliberately not recorded
   here; what each one reports is my paraphrase from its function name and parameters, which is a
   reasonable but not certain reading in a few cases (`bgp_no_conn_to_msfc_alt_nbr_log_write`,
   `bgp_attempt_to_create_bad_connection_log_write`).
5. **The `oms_routing_convergence` package was not read.** So the shape of the four convergence
   series (§16.3) — what "Activity" counts, how "Duration" is measured and when each sample is
   written — is unverified. OSPF uses the same package, so `spec-ospf.md`'s findings should be
   reused rather than re-derived.
6. **The IP and TCP packages were read only for the two constants I needed**
   (`TCPC_BGP_RESERVED_PORT` = 179, confirmed in `include/tcp_api_v3.h`). The semantics of
   `Ip_Rte_Policy_List_Apply`, `Inet_Acl_Apply_Route`, `Ip_Acl_List_As_Apply_Path`,
   `Ip_Acl_List_Comm_Apply_List`, `inet_rte_map_ip_address_match` and the `IpT_Acl_Pre_Override`
   mechanism are **not** verified beyond how BGP calls them. Our policy engine has to match those
   semantics too, and they belong to the IP module's own study.
7. **The node models were not inspected.** I did not open any `.nd.m`, so the exact module names,
   stream indices and inter-module wiring of a standard OPNET BGP router are unverified; §19.2 is
   my proposal, not a transcription.

### 21.2 Could not be decoded with confidence

8. **A few attribute defaults.** The `.pr.m` attribute records were decoded by hand and the slot
   layout verified against `xxd`. The fact-check pass decoded `Failure Detection Mode` (§15.1) and
   the whole flow-analysis-only group of §15.1.1, so those are no longer open. Still **not**
   decoded: the per-peer **weight** attribute, the route-reflector client toggle and the
   default-information-originate policy string — only their names are known, from the code.
   Anything in §15 not shown with a concrete value is unverified. One systematic caveat the
   fact-check added: the same attribute name occurs several times in `bgp.pr.m` under different
   parents (router-wide, address-family, neighbour, and the four group/template subtrees) with
   **different** defaults and symbol maps, so a decoded value is only meaningful together with the
   subtree it came from — see §15.4.1 for the case where that bit the original draft.
9. **The `.pk.m` "set / unset" slot.** I read it as "is this field initialised when the packet is
   created". That is consistent with every field in all four formats (the two zero-size
   optional-parameter fields and the three UPDATE structure fields are `unset`, everything else is
   `set`) but I did not confirm it against the OPNET documentation or by a run.
10. **Field index order.** I report fields in file order and treat that as the field index. The
    trailing integer in each field record (1, 3, 4, 2, 5, 6, 7, 8, 9 for OPEN) is **not** the index
    — it is some creation or draw-order id. Since the model addresses every field by name
    (`op_pk_nfd_set`/`_get`), the index does not matter for behaviour, but if we ever encode a BGP
    packet to real bytes the order must be re-derived.
11. **`Start Time`'s distribution semantics.** The default decodes as `constant (70)`, which I read
    as a deterministic 70 s. Whether the model draws once per node or once per neighbour, and
    whether `bgp_neighbor_start_schedule` adds any offset, is unverified — I did not read that
    function.
12. **`Scan Time` units and the exact scan body.** The default decodes as 60 with a
    `Not Configured` symbol; `BGPC_TIMER_SCAN_NOT_USED` = −1. What `bgp_support_periodic_scan`
    actually does, in what order, and whether it can invoke more than one child per pass is
    unverified.

### 21.3 Inferred, not observed

13. **Hold time 0.** §5.4 states there is no zero check in `bgp_neighbor_hold_time_value_set`,
    which is verified. What actually happens at run time if a peer advertises 0 (an immediate
    hold-timer expiry, or a fatal error from the double-arm check) is **not** verified.
14. **The `op_prg_list_remove(list, count_i)` loop** in the speaker's `Update Message` state
    (§9.7). I read the code and describe the hazard; whether it ever misbehaves in practice depends
    on `num_new_routes` always equalling the list size, which I believe but did not prove.
15. ~~The reachability of the `Confed_Ebgp` misclassification in decision step 7.~~ **Resolved by
    the fact-check.** It is unreachable, and the argument is now in §10.4: the only call sites of
    `bgp_support_local_as_add` ask for `As_Sequence` or `As_Confed_Sequence`, a path always starts
    with one `As_Sequence`, and a route file is parsed into exactly one segment, so a second segment
    means a confederation prepend and nothing else.
16. **Row 45 of §18** (reflected routes and policy). I verified that the outbound policy call has no
    `reflected_route` guard. Whether the configured route maps on a reflector in practice ever
    change a reflected route is not something I tested.
17. **`BgpT_Error_Code` values 0, 1, 2 and 4** (`Message_Header`, `Open_Message`, `Update_Message`,
    `FSM`) are never sent and never recorded. This one I can state as **VERIFIED**: a grep for
    `error_code =` and for `BgpC_Error_Code_` across all five BGP sources finds the assignments only
    in `bgp_conn.pr.c` (the five teardown branches of §4.4 plus the two send sites of §7.5.1), and in
    `bgp.pr.c` a single **read** of `error_code`, in `Open Confirm` (§3.7). No other file mentions
    the enum at all.
18. **Whether any message is validated at all.** I found no header-length check, no marker check, no
    type-range check and no path-attribute validation. The absence of a NOTIFICATION with error code
    0, 1 or 2 is consistent with that, but "OPNET performs no BGP message validation" is an
    inference from what I did not find, not a verified statement.
19. **`BGPC_TCP_ABORT` = 0 as an interrupt code.** The constant is 0, which collides with any other
    remote interrupt whose code is 0. The IDLE enter executives test `(OPC_INTRPT_REMOTE &&
    BGPC_TCP_ABORT == intrpt_code)`, so any remote interrupt with code 0 takes the TCP-abort branch.
    Whether TCP ever sends a code-0 remote interrupt that is **not** an abort is unverified.
20. **`FAST_FALLOVER` not testing the interrupt type** (§12.5). Verified in the macro; whether any
    non-observer interrupt actually carries `IPC_INTRPT_TYPE_LINK_FAIL` is unverified.

### 21.4 Needs the reference simulator

21. **Every number marked (reference) in §20.12.** No scenario of ours has yet been run inside the
    reference simulator — `sim/HANDOFF.md` records that the validate module still has no
    `opnet.ref` capture. Until one exists, the §20.12 comparison cannot be written, and the
    computed numbers in §20.1–§20.11 are the only acceptance criteria available.
22. **The real UPDATE sizes on the wire.** My §20.2 figures follow the verified formula, but the
    formula's two defects (rows 17 and 18 of §18) mean I would like one captured UPDATE size per
    scenario to confirm that the defects really do take effect rather than being cancelled
    somewhere I did not read.
23. **The collision outcome in a two-router test** (test 24). The rule is verified from the code;
    which side actually survives depends on the relative BGP identifiers *and* on the exact
    interleaving of the two OPENs, which only a run settles.
24. **Whether the passive listen can accept two inbound connections in one event** (§6.1, §19.4).
    The re-arm is scheduled at the current simulated time, so the answer depends on the kernel's
    event ordering within one time instant, which I did not test.
25. **`TcpApi` behaviours** (§19.4 items 3 and 4): the re-armable passive open and the writable
    open-indication ICI. I read `api.hpp` only. These must be checked in `api.cpp` and in the
    `tcp` module's tests before the `bgp` module is written, because the whole inbound path depends
    on them.

### 21.5 Out of scope of this document

26. **BGP/MPLS VPNs (VPNv4), 6PE and VRFs.** The structures, the AFI/SAFI handling and the
    MP_REACH/MP_UNREACH translation are described because they shape the UPDATE size formula and the
    export pipeline, but the VPN behaviour itself — route distinguishers, route targets, the
    PE-CE conversions, the LSP requirement — is not specified here and should get its own document
    when the MPLS module is written.
27. **IPv6.** The model shares one code base for IPv4 and IPv6 and I noted the switches where I met
    them (next-hop translation to mapped or compatible addresses, the per-family prefix sizes, the
    RIPng/RIP redistribution exclusions). A full IPv6 specification needs a separate pass.
28. **Multiple BGP processes per node.** The model forbids it (`IPC_NO_MULTIPLE_PROC`), so there is
    nothing to specify, but if we ever want it the whole `source_id` story in §19.3 has to be
    revisited.
