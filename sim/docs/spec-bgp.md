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
- `BgpT_Packet_Type`: `None`=0, `Open`=1, `KeepAlive`=2, `Update`=3, `Notification`=4. **This is
  OPNET's internal numbering and it is not the RFC's** (RFC: OPEN 1, UPDATE 2, NOTIFICATION 3,
  KEEPALIVE 4). The numbers that go on the wire are the packet formats' `Type` field defaults, which
  are 1 / 3 / 4 / 2 respectively — see §7.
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

(section unwritten)

---

## 4. `bgp_conn` — per-peer connection FSM

(section unwritten)

---

## 5. Timers

(section unwritten)

---

## 6. TCP transport: how the peer session is opened

(section unwritten)

---

## 7. Packet formats, field by field

(section unwritten)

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
