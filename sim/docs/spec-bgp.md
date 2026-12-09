# spec-bgp — OPNET Modeler 14.5 BGP-4 (`bgp` / `bgp_conn`)

Behaviour specification for a from-scratch NetLab `bgp` module, written from a study of the real
OPNET 14.5 standard model library on this machine (`~/opnet_std/std/bgp/`,
`~/opnet_std/std/include/bgp*.h`). Everything below is a paraphrase in our own words; no OPNET
text, code, comment or model file is reproduced. Identifier names (states, events, attributes,
statistics, packet fields, constants) are kept verbatim, because our implementation must expose the
same names — that is a fact about the interface we have to reproduce, not copied prose.

The reader is an engineer who will implement BGP-4 in C++23 on the NetLab process/FSM engine
(`sim/docs/process.md`) without ever looking at OPNET.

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
| 1 | `Create_Connection` | forced | creates one `bgp_conn` child per configured neighbour and opens the passive listen |
| 2 | `Active` | unforced | the idle/dispatch state — the only state that blocks waiting for work |
| 11 | `Receive` | forced | pulls one packet off the TCP stream, reads its `Type`, fills `BgpT_Intrpt_Info` |
| 4 | `Data Arrival` | forced | dispatch for OPEN / KEEPALIVE / NOTIFICATION: collision check, then invoke the child |
| 6 | `Update Message` | forced | dispatch for UPDATE: invoke the child, then run the decision process and propagate |
| 3 | `Open Indication` | forced | a peer is doing the active open towards us: accept or reject |
| 9 | `Open Confirm` | forced | handles a TCP indication with code `TCPC_IND_NONE` |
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
| `BGP_START` | self interrupt with code `BGPC_PROCESS_START` **or** a recovery interrupt after the configured start time whose source is this node |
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
| `NEED_TO_WAIT` | simulated time since the failure is ≤ the router hold time |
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
        copy dup's policy, send-community, next-hop-self and filter settings into conn
        if dup.state == Idle:
            remove dup from the connection list and destroy its child process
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

### 3.7 Node failure and recovery

On `NODE_FAILURE` the speaker enters `Node failure` and stays there, looping on the default
transition, until a self interrupt with code `BGPC_RECOVERY_WAIT_EXPIRY` arrives
(`RESTART`), at which point `bgp_node_recovery_handle()` runs and the FSM returns to `Active`.
The dwell is governed by `NEED_TO_WAIT`, i.e. the elapsed time since `failure_time` compared with
the router hold time. **VERIFIED** `[bgp.c]` (state 8 transitions, `NEED_TO_WAIT`, `RESTART`).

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
| `JITTER` | `1 − U(0, 0.25)`, i.e. a uniform multiplier in [0.75, 1.0) |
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
        if that list is not empty:
            conn.unreachable_rte_exists = true
            schedule a process interrupt to the PARENT, now, with code = my peer id
        if conn.locally_initiated:
            start the Restart timer (60 s)
    elif MAX_RETRY_COUNT_REACHED:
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
            schedule a process interrupt to the PARENT, now, with code = my peer id
        if conn.locally_initiated: start the Restart timer
    else:                                       # collision close, or peer reset
        stop the Hold timer
        conn.unreachable_rte_list = withdraw_all_exchanged_routes()
        if not empty: conn.unreachable_rte_exists = true
        conn.error_code = Cease
        # NOTE: no Restart timer in this branch
conn.state = Idle
```

Three asymmetries a reimplementation must reproduce exactly:

1. The **TCP-abort** and the **else (cease)** branches set `unreachable_rte_exists` but do **not**
   schedule the parent interrupt; the hold-timer/fallover and the notification branches do. In the
   abort/cease cases the parent learns about the withdrawal because it is the parent that invoked the
   child in the first place and checks the flag right after the invocation returns (§3.4).
2. The Restart timer is armed **only** when this node was the active opener.
3. The `else` branch (collision close / peer reset) does **not** arm the Restart timer at all, so a
   connection closed for collision never retries on its own.

**VERIFIED** `[conn.c]` IDLE enter execs.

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

- A **NOTIFICATION** received in `ESTABLISHED` is not handled in the exit executives at all; it is
  caught purely by the `ERROR` condition (`ERROR_NOTIFICATION`) and the FSM leaves for `IDLE`, where
  the teardown is done. The packet is therefore destroyed in `IDLE`'s exit executives on the next
  invocation, not here. **VERIFIED** `[conn.c]`.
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
| iBGP MRAI | hard-wired to `BGPC_MRAI_TIMER_FOR_IBGP` = **30 s** |
| eBGP MRAI | configurable per neighbour (see §15) |
| jitter added when re-arming | `BGPC_MRAI_TIMER_JITTER` = 0.001 |
| compliance result codes | `BGPC_MRAI_COMPLIANT` = true, `BGPC_MRAI_NONCOMPLIANT` = false |

**VERIFIED** `[bgp.h]` for all four. The hash key is built by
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
`conn.update_source_addr`. It is set from the `Update Source` neighbour attribute; when that is not
configured, `bgp_conn_local_interface_address_find()` resolves it by walking the node's IP
interfaces and matching the peer address against each interface's address range, and if no interface
matches it writes the "no local interface" log. For an iBGP peer with a loopback configured, the
loopback address is preferred. **VERIFIED** `[conn.c]` (`bgp_conn_local_interface_address_find`,
`CONNECT` enter execs comment and the `tcp_conn_open_options_local_addr_set` call), `[log.h]`
(`bgp_conn_no_local_interface_log_write`).

`LOCAL_INTF_FIND` runs as the *transition action* on both edges into `OPEN_SENT`
(`CONNECT → OPEN_SENT` and `ACTIVE → OPEN_SENT`), i.e. after TCP is up and before the OPEN is built.
**VERIFIED** `[conn.c]` (the two `FSM_CASE_TRANSIT` entries carry `LOCAL_INTF_FIND`).

### 6.5 Half-closed connections

The speaker deliberately tolerates data arriving for a connection it no longer has: if no connection
matches the ICI's `conn_id` in `Data Arrival`, it sets `continue_processing = false` and destroys the
packet instead of aborting the simulation. The code's own comment explains why: after the child told
TCP to close, a lost FIN can leave TCP half-closed and the peer may keep sending. Our port must do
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
`Max_Retries` (5), `Tcp_Abort` (6), `Fast_Fallover` (7), `Cease` (8, in the catch-all teardown
branch). `Message_Header` (0), `Open_Message` (1), `Update_Message` (2) and `FSM` (4) are defined
but I found no send site for any of them. **VERIFIED** `[conn.c]` (every
`bgp_conn_notification_message_send` call site and every `conn_info_ptr->error_code =` assignment in
the file).

So in practice **OPNET's BGP sends exactly two NOTIFICATION error codes, 3 and 8, always with
subcode 0 and 19 octets of unwritten data.** That is a large simplification and it determines what an
acceptance test can assert.

---

## 8. Path attributes

(section unwritten)

---

## 9. Routing tables and route entries

(section unwritten)

---

## 10. The best-path decision process

(section unwritten)

---

## 11. iBGP vs eBGP, next-hop-self, route reflection, confederations, peer groups

(section unwritten)

---

## 12. Loop prevention, synchronisation, aggregation

(section unwritten)

---

## 13. Policy

(section unwritten)

---

## 14. Redistribution and network statements

(section unwritten)

---

## 15. Attributes: exact names and defaults

(section unwritten)

---

## 16. Statistics

(section unwritten)

---

## 17. Log messages

(section unwritten)

---

## 18. Deliberate simplifications versus RFC 4271

(section unwritten)

---

## 19. How this plugs into the existing NetLab modules; missing `op_*` KPs

(section unwritten)

---

## 20. Acceptance tests

(section unwritten)

---

## 21. What I could not verify, and why

(section unwritten)
