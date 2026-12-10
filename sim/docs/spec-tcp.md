# spec-tcp — OPNET Modeler 14.5 TCP (tcp_manager_v3 / tcp_conn_v3) and the TPAL transport-adaptation layer

Behaviour specification for the NetLab `tcp` module (and the application-facing `tpal` glue),
written from a study of the real OPNET 14.5 standard model library on this machine
(`~/opnet_std/std/`). Everything below is a paraphrase in our own words; no OPNET text, code or
model file is reproduced. Names of states, attributes, statistics, ICI fields and packet fields
are kept verbatim because our implementation must expose the same names.

Every fact carries a source tag. Tags:

| tag | file inspected (all under `~/opnet_std/std/`) |
|---|---|
| `[mgr.c]` | `tcp/tcp_manager_v3.pr.c` (generated C of the manager process, 2834 lines, read fully) |
| `[conn.c]` | `tcp/tcp_conn_v3.pr.c` (connection process, 12847 lines, read fully) |
| `[tao.c]` | `tcp/tcp_conn_tao_v3.pr.c` (T/TCP variant; FSM extracted) |
| `[mgr.m]` / `[conn.m]` | `tcp/tcp_manager_v3.pr.m`, `tcp/tcp_conn_v3.pr.m` (binary; attribute table, symbol maps, defaults and statistic declarations decoded with `strings` + a length-prefixed tokenizer) |
| `[tcp_v3.h]` `[api.h]` `[timer.h]` `[seg.h]` `[sup.h]` | `include/tcp_v3.h`, `tcp_api_v3.h`, `tcp_timer.h`, `tcp_seg_sup.h`, `tcp_support.h` |
| `[timer.c]` `[sup.c]` `[segsup.c]` `[api.c]` | `tcp/tcp_timer.ex.c`, `tcp_support.ex.c`, `tcp_seg_sup.ex.c`, `tcp_api.ex.c` |
| `[pk]` | `tcp/tcp_seg_v2.pk.m`, `rip/udp_dgram_v2.pk.m` |
| `[ici]` | `tcp/tcp_command_v3.ic.m`, `tcp_open_ind.ic.m`, `tcp_open_ind_inet.ic.m`, `tcp_status_ind.ic.m`, `tpal/tpal_req.ic.m`, `tpal_ind.ic.m`, `tpal_serv_reg.ic.m`, `tpal_rsvp_ind.ic.m`, `rip/udp_command_v3.ic.m`, `udp_command_inet.ic.m`, `rsvp/rsvp_req.ic.m` |
| `[tpal.c]` `[tpal_tcp.c]` `[tpal_udp.c]` `[tpal_rsvp.c]` `[tpal_api.c]` `[tpal.h]` | `tpal/tpal_v3.pr.c`, `tpal_intf_tcp_v3.pr.c`, `tpal_intf_udp_v3.pr.c`, `tpal_intf_rsvp.pr.c`, `tpal_api.ex.c`, `include/tpal.h`, `tpal_api.h`, `tpal_ip_v3.h` |
| `[udp.c]` `[udp.h]` | `rip/rip_udp_v3.pr.c`, `include/udp_api.h` |
| `[nd]` | `ethcoax/ethcoax_wkstn_adv.nd.m` (module graph and promoted statistics of a standard workstation) |
| `[ipenc.c]` | `ip/ip_encap_v4.pr.c` (how the IP layer sizes the datagram around a TCP segment) |
| `[notes]` | `/home/user/netlab/docs/opnet-study/02-process-models-and-kernel.md` (earlier study notes) |
| `[doc.pk]` | OPNET 14.5 Packet package reference (`03_37_Pk.pdf` in the installed documentation set, extracted with `pdftotext`): packet total-size semantics |
| `[doc.tcp]` `[doc.tpal]` | OPNET 14.5 standard-model descriptions `TCP_Model_desc.pdf`, `TPAL_Model_desc.pdf` (same set): model inventory, interface tables, FAQ on retransmission limits |
| `inferred` | not directly visible in the files; derived from behaviour or from RFC text; must be confirmed by an acceptance test |

Verification pass (2026-12-08, second author): every state list, transition condition list, constant, ICI field list, statistic name,
timer formula and preset value quoted below was re-checked against the files named above with `grep`/`strings`/`xxd` and a
length-prefixed tokenizer over the binary `.pr.m`; the doubles in the preset tables were decoded from their IEEE-754 big-endian
words. Corrections made in that pass are marked `(corrected)`.

Implementation pass (2026-12-09, `sim/modules/tcp`): every mechanism below was ported to
`netlab::tcp` (`tcp_manager_v3`, `tcp_conn_v3`) on the process-model engine and covered by tests.
Corrections the port found are marked `(port)`; the module's own notes, its deviations from this
document and what it leaves out are in `sim/docs/tcp.md`.

Independent fact-check (2026-12-08, third author): FSM state lists and counts (9 / 12 / 19 states; 11+7 / 35 / 76 transition
conditions), every arc target and arc action of `tcp_conn_v3`, all `TCPC_*`/`TPALC_*`/`UDPC_*` codes, the timer and RTO formulas,
the ISS clock, cwnd/ssthresh update sites, SACK block limits, statistic registrations, ICI field lists and defaults, packet field widths,
the 17 node-model statistics, the application-name table, the TCB lookup helpers and the full attribute/preset binary were re-derived
from the installed files with an independent tokenizer. Two factual errors and one unsound inference were found and fixed; they are
marked `(fact-check)`: the TIME_WAIT timer is *restarted* (not cancelled) by events in TIME_WAIT (§5.6, §13.3), the Solaris 2.6/2.8/2.9
presets store `Maximum ACK Delay` = 0.1 s (not 0.05), and the `As Specified` label of the `Full-Featured` preset cannot be resolved from
the stored integer (§7.2, §15).

Table of contents

1. Module and process inventory, node wiring
2. Constants and enumerations
3. `tcp_manager_v3` — state table and per-event behaviour
4. `tcp_conn_v3` — state table, transitions, event derivation
5. `tcp_conn_v3` — algorithms (send path, receive path, ACKs, RTO, retransmission, congestion control, ECN, close)
6. `tcp_conn_tao_v3` — differences
7. Attributes ("TCP Parameters") and presets
8. Packet formats
9. ICIs and interrupts between layers
10. Statistics
11. Timers, constants and formulas (summary)
12. TPAL: `tpal_v3`, `tpal_intf_tcp_v3`, `tpal_intf_udp_v3`, `tpal_intf_rsvp`, UDP module
13. Known OPNET simplifications and deviations from the RFCs
14. Acceptance tests
15. Open points

---

## 1. Module and process inventory, node wiring

| process model | kind | role |
|---|---|---|
| `tcp_manager_v3` | root process of the `tcp` processor module, one per node | reads the `TCP Parameters` attribute once, owns the TCB list and a dispatch table, allocates connection ids and ephemeral ports, demultiplexes segments from IP and commands from applications to the per-connection child, answers unmatched segments with RST, writes node-level statistics. `[mgr.c]` |
| `tcp_conn_v3` | dynamic child, one per connection | the RFC 793 state machine plus all data-transfer logic (buffers, windows, RTO, congestion control, options, ECN). `[conn.c]` |
| `tcp_conn_tao_v3` | dynamic child, used instead of `tcp_conn_v3` when `Acceleration.Accelerated Open` is Enabled | same code base plus RFC 1644 T/TCP (TAO) half-synchronised states. `[mgr.c] [tao.c]` |
| `tpal_v3` | root process of the `tpal` module | transport protocol adaptation layer: service registry, server selection, dispatch of application requests to a per-transport interface child. `[tpal.c]` |
| `tpal_intf_tcp_v3` | child of `tpal_v3`, one per node | maps TPAL sessions to TCP connections through the TCP API. `[tpal_tcp.c]` |
| `tpal_intf_udp_v3` | child of `tpal_v3` | maps TPAL sessions to UDP ports. `[tpal_udp.c]` |
| `tpal_intf_rsvp` | child of `tpal_v3`, created once if TCP or UDP is present | application side of RSVP (Path/Resv decisions) for TCP/UDP sessions. `[tpal_rsvp.c]` |
| `rip_udp_v3` | root process of the `udp` module | UDP: port table, encapsulation into `udp_dgram_v2`, demux to applications. `[udp.c]` |
| `tcp_traffic_analyzer` | separate helper node/process | post-processing helper, not part of the data path (not specified here). `[notes]` |

Node wiring (standard workstation/server node models) `[nd]`:

- Module names: `application` (process `gna_clsvr_mgr`), `tpal` (`tpal_v3`), `tcp` (`tcp_manager_v3`), `udp` (`rip_udp_v3`), `rsvp` (`rsvp`), `ip_encap` (`ip_encap_v4`), `ip` (`ip_dispatch`), `dhcp` (`dhcp_mgr`).
- Streams are bidirectional pairs. The TCP module uses input stream 0 / output stream 0 towards `ip_encap` (`TCPC_INSTRM_NETWORK = TCPC_OUTSTRM_NETWORK = 0`); every other stream index (>= 1) is an application (TPAL) stream. Applications may have several stream pairs to TCP. `[tcp_v3.h] [mgr.m process description]`
- The UDP module similarly has one pair to `ip_encap` (indices discovered through the process registry at init, not hard-wired) and pairs to `tpal`, `rip`, `dhcp`. `[udp.c]`
- `tpal` has one stream pair to each transport (`tcp`, `udp`, …) and one pair per attached application module; which neighbour is a transport is decided at init by looking up the neighbour's process-registry record: a neighbour that registered a `protocol` attribute (`tcp`, `udp`, `aal`, `x25`, `fr`, `ncp`, `ddp`, `fc_trans`) is a transport, anything else is an application. `[tpal.c]`
- The promoted node attribute is `tcp.TCP Parameters` (default symbol `Default`). Statistic names that the standard workstation node model exposes under the `tcp` module (corrected; 17 names): `tcp.Active Connection Count`, `tcp.Connection Aborts`, `tcp.Delay (sec)`, `tcp.Flight Size (bytes)`, `tcp.Load (bytes)`, `tcp.Load (bytes/sec)`, `tcp.Load (packets)`, `tcp.Load (packets/sec)`, `tcp.Received Segment Ack Number`, `tcp.Retransmission Count`, `tcp.Segment Delay (sec)`, `tcp.Send Delay (CWND) (sec)`, `tcp.Send Delay (Nagle's) (sec)`, `tcp.Send Delay (RCV-WND) (sec)`, `tcp.Sent Segment Ack Number`, `tcp.Traffic Received (bytes)`, `tcp.Traffic Received (packets)`. The per-connection statistics are registered dynamically by the processes (§10.2) and are therefore not listed in the node file. `[nd]`

Process registry (`oms_pr`) records written at init:

| process | attributes registered |
|---|---|
| `tcp_manager_v3` | `protocol = "tcp"`, `Local Port` = pointer to the node's next-available-port integer, `Dt Handle` = the dispatch table handle. `[mgr.c]` |
| `rip_udp_v3` | `protocol = "udp"`. `[udp.c]` |
| `tpal_v3` | `protocol = "tpal"`, `module id`. `[tpal.c]` |
| `tpal_intf_tcp_v3` | `protocol = "tpal_map"`, `address_map` (TPAL name → IP address map). `[tpal_tcp.c]` |

Both TCP and UDP also register themselves with IP as higher-layer protocols (`"tcp"` with id `IpC_Protocol_Tcp`, `"udp"` with `IpC_Protocol_Udp`). `[mgr.c] [udp.c]`

Initialisation ordering: the manager does its registry registration in its `init` enter executive and then schedules a self interrupt at the current time so that lower layers can register before it continues; `tpal_v3` waits through four consecutive zero-delay self interrupts (`pre_init` → `pre_init_0` → `pre_init_1` → `pre_init_2` → `pre_init_3` → `init`) before it scans its streams, and each TPAL interface child waits one more zero-delay self interrupt before registering its IP address, because IP addresses are assigned during IP's own init. Our implementation must preserve "TCP/UDP registered before TPAL scans; IP addresses assigned before TPAL maps names". `[mgr.c] [tpal.c] [tpal_tcp.c]`

---

## 2. Constants and enumerations

Application → TCP command codes (remote-interrupt code, ICI `tcp_command_v3`) `[api.h]`:

| name | value |
|---|---|
| `TCPC_COMMAND_OPEN_ACTIVE` | 1 |
| `TCPC_COMMAND_OPEN_PASSIVE` | 2 |
| `TCPC_COMMAND_SEND` | 3 (not used as an interrupt code: SEND is a packet on a stream > 0) |
| `TCPC_COMMAND_RECEIVE` | 4 |
| `TCPC_COMMAND_CLOSE` | 5 |
| `TCPC_COMMAND_ABORT` | 6 |
| `TCPC_COMMAND_STATUS_IND` | 10 (child → manager, `[tcp_v3.h]`) |

TCP → application status values (ICI `tcp_status_ind.status`) `[api.h]`:

| name | value | meaning |
|---|---|---|
| `TCPC_IND_NONE` | 0 | |
| `TCPC_IND_SEG_FWD` | 1 | data forwarded on the application stream (accompanies the packet) |
| `TCPC_IND_ESTAB` | 2 | connection fully established |
| `TCPC_IND_CLOSED` | 3 | connection closed normally |
| `TCPC_IND_ABORTED` | 4 | connection aborted (RST received/sent, retransmission limit, application ABORT) |
| `TCPC_IND_CONNECT_REQUEST` | 5 | forced interrupt code used with `tcp_open_ind` when a SYN arrives at a listener |
| `TCPC_IND_CONNXN_REJECT` | 6 | value the application may write back into `tcp_open_ind.accept status` |
| `TCPC_IND_CONNXN_ACCEPT` | 7 | |
| `TCPC_IND_CONNECT` | 8 | |
| `TCPC_IND_FIN_RECEIVED` | 9 | peer's FIN received (half close) |

"Unspecified"/"invalid" codes: stream index 0, connection id 0, port -1 (`TCPC_PORT_UNSPEC`), invalid connection id -1. Ephemeral port range 1024 … INT_MAX-1, `TCPC_NO_AVAIL_PORT = 0`. BGP's reserved port 179 is special-cased (no open indication, no low-window log). Options for sending data: `TCPC_OPT_FIN = 0x01`, `TCPC_OPT_URG = 0x20`. `[api.h]`

Internal event codes handed from manager to child (`TcpT_Event.event`) `[tcp_v3.h]`:

| code | name | code | name |
|---|---|---|---|
| 0 | NONE | 12 | RCV_ACK_OF_FIN |
| 1 | OPEN_ACTIVE | 13 | RCV_FIN_ACK_OF_FIN |
| 2 | OPEN_PASSIVE | 17 | TIMEOUT_TIME_WAIT (self interrupt code) |
| 3 | SEND | 18 | PASSIVE_RESET |
| 4 | RECEIVE | 19 | ABORT_NO_RST |
| 5 | CLOSE | 20 | RCV_SYN_TAO |
| 6 | ABORT | 21 | RCV_SYN_TAO_FIN |
| 7 | SEG_ARRIVAL | 22 | CLOSE_TAO |
| 8 | RCV_SYN | 23 | RCV_FIN_ACK_OF_SYN |
| 9 | RCV_SYN_ACK | 24 | SEND_CLOSE |
| 10 | RCV_ACK_OF_SYN | | |
| 11 | RCV_FIN | | |

Header flag bits (`flags` field): FIN 0x01, SYN 0x02, RST 0x04, PSH 0x08, ACK 0x10, URG 0x20, ECE 0x40, CWR 0x80. `[tcp_v3.h]`

Option-status attribute values: Disabled 0, Enabled 1, Passive 2. `[tcp_v3.h]`

Enumerations `[tcp_v3.h]`: delayed-ACK scheme {Purely_Timer_Based=0, Segment_And_Timer_Based=1}; flavour {Basic, Tahoe, Reno, New_Reno}; fast recovery attribute {None=0, Reno=1, New_Reno=2}; segment send threshold {MSS_Boundary=0 (false), Byte_Boundary=1 (true)}; receive-buffer architecture {None=0, Windows=1, Solaris=2}; Nagle {Disabled=0, Enabled_RFC=1, Enabled_Optimized=2 ("Per-Send")}; retransmission limit mode {By_Attempts=0, By_Interval=1}; ECN status bitmask {Supported 0x01, Send_ECE 0x02, ECE_Rcvd 0x04, Send_CWR 0x08, CWR_Sent 0x10, CWR_Rcvd 0x20}.

Numeric constants `[conn.c] [seg.h] [tcp_v3.h]`:

| constant | value | use |
|---|---|---|
| 2MSL (TIME_WAIT duration) | 10.0 s (deliberately not 240 s, to free memory sooner) | TIME_WAIT self interrupt |
| max advertised window without scaling | 65535 | window field clamp, `ssthresh` init |
| max window-scale shift | 14 | option negotiation |
| max window with scaling | 1 073 725 440 (= 65535 << 14) | clamp, `ssthresh` init when scaling on |
| SACK block size | 8 bytes | header accounting |
| SACK max blocks per segment | 4 (3 when timestamps are also used) | option build |
| timestamp option size | 12 bytes | data-space accounting |
| kind/length block | 2 bytes | SACK option accounting |
| MSS option size | 4 bytes; window-scale option 4 bytes; CC/CC.NEW/CC.ECHO 6 bytes | SYN option accounting |
| `TCPC_MSS_AUTO_ASSIGNED` | 2 147 483 000 | sentinel meaning "derive MSS from first IP interface MTU" |
| `TCPC_ISS_AUTO_COMPUTE` | -1 | initial sequence number from simulation time |
| default MSS when no interface found | 1460 | auto-assign fallback |
| connection-statistics dimension | 32 (indices 0..31; connection ids start at 1, so 31 connections per node get per-connection statistics) | `[mgr.c] [conn.m]` |
| manager dispatch table initial size | 32; TCB pool block 32; event pool 16 | memory only |
| timer granularity "Not Used" | -1.0 | `[timer.h]` |
| max retransmission interrupt code | 10 (`TCPC_MAX_RETRANS_REACHED`) | procedure-call interrupt |
| sequence comparison | modulo 2^32: a < b iff 0 < (b - a) < 2^31 (unsigned arithmetic) | all seq tests |

---

## 3. `tcp_manager_v3` `[mgr.c]`

### 3.1 State table

| state | forced? | enter executive | exit executive |
|---|---|---|---|
| `init` | unforced (initial) | init notification log; init state variables (see 3.2); allocate event record; create dispatch table; register in process registry; schedule self interrupt at t=now; register as IP higher-layer protocol `tcp`; schedule an end-of-simulation procedure call that prints the "low receive window" warnings | if the interrupt is not FAIL/RECOVER: discover a LAN (`lan_mac`) process in the node to learn whether this is a LAN object (server id = workstation count); on FAIL/RECOVER from own node set/clear `node_failed` |
| `active` | unforced | clear the event record (event NONE, no packet, flags 0, num_pks 0) | read interrupt type; on ENDSIM print the connection table if `Connection Information = Print`; on FAIL/RECOVER from own node set/clear `node_failed`; otherwise read stream index or code and the ICI (log if ICI missing) |
| `OPEN`, `SEND`, `RECEIVE`, `CLOSE`, `ABORT`, `SEG_RCV`, `STATUS` | forced | the command handlers of 3.3 | empty |

Transitions (evaluated in this order):

| from | to | condition (in words) |
|---|---|---|
| `init` | `init` | FAIL or RECOVER interrupt whose source is the own node |
| `init` | `active` | default (the self interrupt) |
| `active` | `OPEN` | remote interrupt with code OPEN_ACTIVE (1) or OPEN_PASSIVE (2) |
| `active` | `SEND` | stream interrupt on a stream index > 0 (application data) |
| `active` | `RECEIVE` | remote interrupt code 4 |
| `active` | `CLOSE` | remote interrupt code 5 |
| `active` | `ABORT` | remote interrupt code 6 |
| `active` | `SEG_RCV` | stream interrupt on stream 0 (segment from IP) |
| `active` | `STATUS` | remote interrupt code 10 (from a connection child) |
| `active` | `active` | ENDSIM |
| `active` | `active` | FAIL/RECOVER from own node |
| each forced state | `active` | default |

9 states, 11 transitions (plus the 7 forced returns). The manager never blocks in a forced state; a child invoked from a forced state runs to completion before the manager returns to `active`.

### 3.2 Manager state

TCB list (ordered, insertion at tail); `conn_id_new` starting at 1 and incremented per connection (also when a LISTEN TCB is re-bound to a new application session); per-node "next available local port" integer starting at 1024 and shared by pointer with the TCP API; `port_values_wrapped_around` flag; the `TCP Parameters` structure shared (by pointer) with every child; the node `max_connections` (−1 → unlimited); `node_failed`; a 32-entry diagnostic array for the end-of-run connection table. `[mgr.c]`

One `inet_encap_req` ICI is created per node (static) and reused for every segment the manager itself sends (RSTs); its `dest_addr`/`src_addr` fields are bound to two address variables so only the variables are updated before sending. Children create their own `inet_encap_req` ICI. `[mgr.c] [conn.c]`

TCB record (`TcpT_Tcb`) `[tcp_v3.h]`: `conn_id`, `app_objid` (interrupt source of the OPEN), `strm_index`, `state_name` (16 chars, maintained by the child), `type_of_service`, `inet_support`, `local_port`, `rem_port`, `local_addr`, `rem_addr`, `ecn_status`, child process handle, dispatch table handle and two keys (`local_key`: this TCB's slot; `remote_key`: the peer's slot, learnt from incoming segments), LAN info, pointer to per-connection statistic handles (NULL when the connection id is beyond the statistic dimension), `routing_instance` (VRF, −1 = none).

### 3.3 Command handling

**OPEN (active or passive)**. Read from the command ICI: `conn_id`, `local_port`, `strm_index`, `rem_port`, `inet_support`, `Type of Service`, `routing instance`, `rem_addr`, `local_addr` (NULL → invalid/unset). Then:

1. If `rem_port` is specified (an active open), `Active Connection Threshold` is finite and the number of TCBs with a specified remote port already equals the threshold: write `TCP.Blocked Connection Count` +1, log once per node, and return `conn_id = -1` in the ICI. Passive opens are never blocked.
2. If `strm_index` is 0 pick the stream that connects TCP to the requesting module (its `src stream` attribute) and write it back into the ICI; failure → open fails.
3. If `conn_id` is 0 (new connection):
   - `local_port == -1` → fail (log "local port must be specified").
   - `local_port > 1024` and `local_port <` next-available-port and ports have not wrapped and the port is held by an existing TCB → fail ("port already in use"). (Ports below the running counter are therefore checked against the TCB list; ports at or above it are assumed free.)
   - active open with an unspecified remote port whose 4-tuple matches an existing TCB → fail ("duplicate specification").
   - otherwise, for a passive open (`rem_port == -1`): if a TCB in state `LISTEN` with the same `(local_port, rem_addr, rem_port)` exists (left over from a passive reset), re-bind it: assign a fresh `conn_id`, return `conn_id` and `local_key` in the ICI, set its stream index and routing instance, and do **not** invoke the child. The per-connection statistic handles of the previous incarnation are released at the same time, so the next SYN registers a fresh set under the new id — otherwise every sample of the new connection lands on the old index and keeps the old annotation `(port)`.
   - otherwise create a TCB: `state_name = "OPEN"`, `conn_id = conn_id_new++`, insert into the dispatch table (→ `local_key`), `remote_key` undefined, ECN not supported, LAN info, then update the shared next-available-port: while not wrapped, if `local_port >= 1024` and `local_port >=` next → next = `local_port + 1`; if next reaches INT_MAX−1 set wrapped; once wrapped, next = lowest port ≥ 1024 not used by any TCB (linear scan; 0 if none). Fill ports/addresses/ToS/inet flag/VRF. For an active open write `TCP.Active Connection Count` +1 and register the per-connection statistics (3.5). `app_objid` = interrupt source; append the TCB; return `conn_id` and `local_key`; record diag start time.
4. If `conn_id` is non-zero: look the TCB up by id (log "open of existing connection").
5. If no TCB resulted: log, return `conn_id = -1`. Else fill still-unspecified `rem_port`/`rem_addr` from the ICI, set the event to OPEN_ACTIVE or OPEN_PASSIVE, reject an active open without a valid remote address, create the child (`tcp_conn_tao_v3` if `Acceleration.Accelerated Open` is Enabled, else `tcp_conn_v3`) with parent-to-child memory {TCB pointer, parameters pointer} and invoke it with the event. On any failure the just-appended TCB is removed and freed.

**SEND**. Read `conn_id` and `local_key`, look the TCB up (3.4), take the packet from the interrupt stream. Write `TCP.Load (bytes)` += size/8, `TCP.Load (packets)` +1, `TCP.Load (bytes/sec)`: size/8 then 0.0, `TCP.Load (packets/sec)`: 1 then 0.0 (the extra zero samples make the "sum/time" capture mode correct), the same four per-connection `TCP Connection.Load …` statistics if registered. Flags for the child = (ICI `flags` masked to FIN|URG) | (URG if ICI `urgent` is non-zero). Invoke the child with event SEND. Unknown connection: destroy the packet, log, set `conn_id = -1` in the ICI.

**RECEIVE**. Look the TCB up; invoke the child with event RECEIVE and `num_pks` from the ICI. Unknown connection → log, `conn_id = -1`.

**CLOSE**. Look up; invoke with CLOSE. Unknown → log, `conn_id = -1`.

**ABORT**. Look up; invoke with ABORT. Unknown connection → log and send the application a `tcp_status_ind` with `status = ABORTED` by remote interrupt (code 0) to the interrupt source. In all cases write `TCP.Connection Aborts` +1 (the statistic counts application-issued aborts).

**SEG_RCV (segment from IP)**. Take the packet from stream 0. From the accompanying ICI (`inet_encap_ind`-style, fields `src_addr`, `dest_addr`, `interface_received`, `congestion_experienced`, `vrf_index`, `Type of Service`): remote address = `src_addr`, local address = `dest_addr`. From the segment's `fields` structure: `rem_port = src_port`, `local_port = dest_port`, `local_key = fields.remote_key`, `remote_key = fields.local_key` (the keys are swapped because each side writes its own slot as `local_key`). A packet with an invalid source address is dropped. Then:

- Full match (3.4 `from_addrs`): event = SEG_ARRIVAL, copy `congestion_experienced` into the event, fill the TCB's local/remote address if still unset, store `remote_key`, invoke the child.
- No full match and RST set: drop silently (log `rst received`).
- No full match and ACK set: send a RST with `seq = SEG.ACK`, no ACK bit (log "invalid ACK"); drop the segment.
- No full match and SYN set: if the active-connection threshold is unlimited or not reached, find the best listener (3.4 `best_match`); if found: set its `remote_key`, update diag, register per-connection statistics (passive variant), if the TCB's ToS is −1 ("As Requested by Client") adopt the ToS carried in the ICI, copy `vrf_index`, write `TCP.Active Connection Count` +1, fill local address, invoke the child with SEG_ARRIVAL. If no listener, or the threshold is reached: send RST+ACK with `seq = 0`, `ack = SEG.SEQ + SEG.LEN` and drop.
- Anything else without a match: RST+ACK with `seq = 0`, `ack = SEG.SEQ + SEG.LEN`; drop.
- Destroy the IP indication ICI afterwards.

Manager RST segments: `tcp_seg_v2` with `src_port = local_port`, `dest_port = rem_port`, RST (plus ACK/ack number when requested), `data_len = 0`, keys copied from the received segment, addresses installed in the shared `inet_encap_req` ICI, sent with a forced send on stream 0 (forced because the ICI is reused). `[mgr.c]`

**STATUS (from a child)**. ICI `tcp_status_ind` with `conn_id`, `status`. For CLOSED or ABORTED: write `TCP.Active Connection Count` −1 **if this TCB was ever counted** (see §5.10), remove and free the TCB, record diag end time, destroy the ICI. Any other status: log "unknown indication".

### 3.4 TCB lookup rules `[sup.c]`

- `from_id(conn_id, local_key)`: `conn_id == 0` → none. If `local_key` is defined, fetch the dispatch-table item and accept it only if its `conn_id` equals the requested id; otherwise none (there is no fallback linear search by id).
- `from_addrs(local_key, remote_key, loc_port, rem_addr, rem_port)`: if `local_key` is defined fetch by key (and record `remote_key` on the TCB if it was undefined), returning whatever is there (possibly NULL); else linear scan for an exact `(local_port, rem_port, rem_addr)` match.
- `listen_state_from_addrs(...)`: same as above but the linear scan additionally requires `state_name == "LISTEN"`.
- `best_match(loc_port, rem_addr, rem_port)`: among TCBs whose `local_port` equals the segment's destination port and whose specified fields do not conflict (a TCB with a valid `rem_addr` must equal the segment's source address; a TCB with a specified `rem_port` must equal the source port), choose the one with the most matching specified fields; a TCB whose `strm_index` is the "uninitialised" marker (−1, left by a passive reset and not yet re-bound) is skipped. The winner's `rem_addr`/`rem_port` are filled from the segment. A fully specified listener therefore beats a wildcard listener; among equals the first in list order wins.

### 3.5 Manager statistics

Registered at init (local scope): `TCP.Load (bytes)`, `TCP.Load (packets)`, `TCP.Load (bytes/sec)`, `TCP.Load (packets/sec)`, `TCP.Connection Aborts`, `TCP.Active Connection Count`, `TCP.Blocked Connection Count`, `TCP.Connection Aborts (RST Sent)`, `TCP.Connection Aborts (RST Rcvd)` (the last three handles are placed in the shared parameter structure so children can write them). Per connection (dimensioned by `conn_id`, only when `conn_id < 32`): `TCP Connection.Load (bytes|packets|bytes/sec|packets/sec)`, annotated with `Conn <id> [<app>]: (Port <local>) <-> <remote node> (Port <remote>)`, where `<app>` is derived from the port number (active side: remote port; passive side: local port) by the table Ftp (port 20)→"Ftp", Rlogin (23)→"Telnet", Email (25)→"E-mail", Http (80)→"HTTP", Video (100)→"Video Conf", Database (101)→"Database", Print (102)→"Print", Cust_App (103)→"Custom Application", Voice (104)→"Voice Application", else "Unknown" (the port numbers are the application ports of `include/gna_api.h`, which start at 100 for the non-IANA applications; added while porting). `[mgr.c] [api.c]`

---

## 4. `tcp_conn_v3` — state machine `[conn.c]`

### 4.1 Invocation model

The child is never driven by stream interrupts directly: the manager invokes it with an event record (event code, packet pointer, `num_pks`, flags, `congestion_experienced`). The only interrupts the child receives itself are (a) self interrupt code 17 (TIME_WAIT expiry) and (b) procedure-call interrupts for its timers (retransmission, delayed ACK, persist, max-retransmission). On every invocation the exit executive of the current state runs an "event analysis" step: record the state name in the TCB, refresh trace flags, obtain the event record (static record with event = interrupt code for self interrupts), and if `congestion_experienced` is set in the event, set ECN status bit `Send_ECE`. The exit executive then processes the event and may *replace* the event code (e.g. SEG_ARRIVAL becomes RCV_FIN) before transitions are evaluated. `[conn.c]`

### 4.2 States

| state | forced? | enter executive (summary) |
|---|---|---|
| `init` | forced, initial | read parent memory; initialise variables (4.4); create `inet_encap_req` ICI (fields `dest_addr`, `src_addr` bound by pointer; `Type of Service` set from TCB); create the three buffers (unsent, unacknowledged, receive/reassembly) and the out-of-order list; `cwnd = initial window`; `srtt = RTO_init/2`, `current_rto = RTO_init`, `rttvar = 0`; derive the flavour (4.5); for an active open register the per-connection statistics and choose the ISS; retransmission limits = the "connect" values |
| `LISTEN` | unforced | record state; `passive = 1`; `syn_rcvd = 0`; backoff = 1; `current_rto = RTO_init`; limits = connect values; remember the originally specified remote address/port (for passive reset); ECN status cleared; if no local port → abort; if the event is ABORT/ABORT_NO_RST → abort; if PASSIVE_RESET → send the application `ABORTED` |
| `SYN_RCVD` | unforced | record state; LAN session registration; ABORT → send RST (seq = SND.NXT) and abort; ABORT_NO_RST → abort |
| `SYN_SENT` | unforced | record state; `passive = 0`; LAN registration; if local port, remote port or remote address is unspecified → abort (no RST) |
| `ESTAB` | unforced | record state; send the application `ESTAB` (once); `conn_estab = true`; ABORT → RST + abort; ABORT_NO_RST → abort; else `passive = 0`, limits = data values, deliver buffered data to the application (5.6), then process the send buffers (5.2) |
| `FINWAIT1` | unforced | record state; send `ESTAB` if not yet sent; ABORT → RST + abort; ABORT_NO_RST → abort; else deliver received data, process send buffers |
| `FINWAIT2` | unforced | record state; `ESTAB` if not yet sent; cancel the retransmission timer; ABORT → RST + abort; ABORT_NO_RST → abort; else deliver received data |
| `TIME_WAIT` | unforced | record state; cancel retransmission timer; notify the application `ABORTED` (if event is ABORT/ABORT_NO_RST) else `CLOSED` (once); abort if ABORT*, else schedule self interrupt code 17 at now + 10 s |
| `CLOSING` | unforced | record state; ABORT* → abort (no RST); else deliver received data, process send buffers |
| `CLOSE_WAIT` | unforced | record state; ABORT → RST + abort; ABORT_NO_RST → abort; else deliver received data, process send buffers, and if the receive buffer has no complete packet left send the application `FIN_RECEIVED` (once) |
| `LAST_ACK` | unforced | record state; ABORT* → abort; else process send buffers |
| `CLOSED` | unforced, terminal | record state; destroy the process (termination block runs) |

12 states (11 named RFC states + `init`). The `default` self-transition of every unforced state is where all data/ACK processing happens (exit executive) — the FSM diagram only tracks connection state.

### 4.3 Transitions (35), in evaluation order per state

`CLOSED` is terminal and declares no outgoing arc (the generated model marks the transition as
missing and the state's enter executive destroys the process), so the table below is the complete
arc set: 35 arcs over 12 states. Our port's FSM table holds exactly these 35 `(port)`.

| from | to | condition (event after exit-executive processing) | action on the arc |
|---|---|---|---|
| init | LISTEN | OPEN_PASSIVE | — |
| init | SYN_SENT | OPEN_ACTIVE | SEND_SYN |
| LISTEN | SYN_RCVD | RCV_SYN | SEND_SYN_ACK |
| LISTEN | SYN_SENT | SEND | SEND_SYN |
| LISTEN | CLOSED | CLOSE | — |
| LISTEN | SYN_SENT | OPEN_ACTIVE | SEND_SYN |
| LISTEN | LISTEN | default | — |
| SYN_RCVD | ESTAB | RCV_ACK_OF_SYN | SEND_ACK |
| SYN_RCVD | FINWAIT1 | CLOSE | RSND_SYN_FIN |
| SYN_RCVD | LISTEN | PASSIVE_RESET | — |
| SYN_RCVD | CLOSE_WAIT | RCV_FIN | RSND_SYN_ACK |
| SYN_RCVD | CLOSE_WAIT | RCV_FIN_ACK_OF_SYN | SEND_ACK |
| SYN_RCVD | SYN_RCVD | default | — |
| SYN_SENT | SYN_RCVD | RCV_SYN | RSND_SYN_ACK |
| SYN_SENT | ESTAB | RCV_SYN_ACK | SEND_ACK |
| SYN_SENT | CLOSED | CLOSE | — |
| SYN_SENT | CLOSE_WAIT | RCV_FIN_ACK_OF_SYN | SEND_ACK |
| SYN_SENT | SYN_SENT | default | — |
| ESTAB | FINWAIT1 | CLOSE | SEND_FIN |
| ESTAB | CLOSE_WAIT | RCV_FIN | SEND_ACK |
| ESTAB | ESTAB | default | — |
| FINWAIT1 | CLOSING | RCV_FIN | SEND_ACK |
| FINWAIT1 | FINWAIT2 | RCV_ACK_OF_FIN | — |
| FINWAIT1 | TIME_WAIT | RCV_FIN_ACK_OF_FIN | SEND_ACK |
| FINWAIT1 | FINWAIT1 | default | — |
| FINWAIT2 | TIME_WAIT | RCV_FIN | SEND_ACK |
| FINWAIT2 | FINWAIT2 | default | — |
| TIME_WAIT | CLOSED | TIMEOUT (self interrupt 17) | — |
| TIME_WAIT | TIME_WAIT | default | — |
| CLOSING | TIME_WAIT | RCV_ACK_OF_FIN | — |
| CLOSING | CLOSING | default | — |
| CLOSE_WAIT | LAST_ACK | CLOSE | SEND_FIN |
| CLOSE_WAIT | CLOSE_WAIT | default | — |
| LAST_ACK | CLOSED | RCV_ACK_OF_FIN | — |
| LAST_ACK | LAST_ACK | default | — |

Arc actions:

| action | behaviour |
|---|---|
| SEND_SYN | `tcp_syn_send(no flags)`: resolve auto MSS (5.1), send a SYN at `ISS` with options, (re)start the retransmission timer |
| SEND_SYN_ACK | same with the ACK flag (ECE set on the SYN-ACK when ECN was negotiated) |
| RSND_SYN_ACK | resend the SYN (with ACK if a SYN was received): halves `ssthresh` to max(flight/2, 2·MSS), `cwnd = MSS`, counts as a retransmission in statistics but does **not** increment the attempt counter or back off the RTO; used when a SYN arrives in SYN_SENT (simultaneous open) or a FIN arrives in SYN_RCVD |
| SEND_ACK | schedule an ACK by the configured delayed-ACK scheme (5.4) — **only if `ack_needed` is already set**; the arc action does not set it itself `(port)`. `ack_needed` comes from the segment processing (data that advanced RCV.NXT, a FIN, an unacceptable segment, an ACK of unsent data), so a pure ACK of a SYN never comes from this arc and the three-way handshake stays at three segments |
| SEND_FIN | mark the FIN (`snd_fin_valid`, `snd_fin_seq = SND.MAX + unsent bytes`), set `max_ack_delay = 0` for the rest of the connection, and if both unsent and unacknowledged buffers are empty send the FIN segment now (cancelling a pending delayed ACK so it rides along) |
| RSND_SYN_FIN | mark the FIN as above, then RSND_SYN_ACK |

Events that never cause a transition but are handled in place (self loop + enter executive): ABORT (application abort or RST-with-valid-ACK in SYN_SENT), ABORT_NO_RST (RST or unexpected SYN received in a synchronised state), RECEIVE, SEND in synchronised states, SEG_ARRIVAL that carries only data/ACK.

**SYN_RCVD does not use the generic ACK test** `(port)`. Its exit executive runs the sequence
test, then its own RST handling (passive → PASSIVE_RESET with the full re-initialisation of
§5.10, active → ABORT), the SYN test, queues any data, and then handles the ACK itself: finish
the window-scaling/SACK/timestamp set-up, update the send window and write `Remote Receive
Window Size`, and if `SND.UNA ≤ SEG.ACK ≤ SND.NXT` **cancel the retransmission and
max-retransmission timers**, set `SND.UNA = SEG.ACK`, send the application the `ESTAB`
indication, set `conn_estab` and make the event RCV_ACK_OF_SYN (RCV_FIN_ACK_OF_SYN when the same
segment also carries the FIN); an unacceptable ACK is answered with a RST and the state is kept.
Running the generic ACK test instead would leave the SYN-ACK's retransmission timer armed,
because the handshake-completing ACK is a pure duplicate for that test (SND.MAX = SND.UNA after
the SYN is acknowledged), and a passive connection that never sends data would then retransmit
its SYN-ACK until the attempt limit aborted it.

### 4.4 Variable initialisation (from `TCP Parameters`) `[conn.c]`

`snd_mss = Maximum Segment Size` (may be the auto sentinel); receive-buffer threshold; delayed-ACK scheme; `max_ack_delay`; window scaling / SACK / timestamp status (0/1/2); Nagle mode; Karn flag; limit mode, connect/data attempts and intervals; `retrans_rto = Initial RTO`, `rto_min`, `rto_max`, gains, coefficient; timer granularity; persist timeout; `piggyback_fin`; `tao_supported` (always false in `tcp_conn_v3`).

- `rcv_buff`: if `Receive Buffer == -1` ("Default") → min(4·MSS, 65535), recomputed after MSS negotiation; else the configured value.
- `initial_window_size`: if `Slow-Start Initial Count == -1` ("As defined in RFC-2414") → min(4·MSS, max(2·MSS, 4380)); else count·MSS. Recomputed when MSS is auto-assigned.
- `cwnd = initial_window_size`; `ssthresh` is set to 65535 (or 1 073 725 440 if window scaling ends up enabled) when the first SYN is sent/received.
- `snd_recover = ISS` (end of New-Reno/ECN recovery epoch); send-delay stopwatches zero; notification flags false; `conn_start_time = now`.
- ISS: `Initial Sequence Number == -1` → `fmod(now · 250000, 2^32)` truncated to an unsigned 32-bit integer (a 250 kHz clock as in RFC 793; deterministic, not random despite the attribute's help text), otherwise the configured value. `SND.UNA = ISS`, `SND.NXT = SND.MAX = ISS + 1`. For a passive open the ISS is chosen when the SYN arrives.

### 4.5 Flavour derivation

| Fast Retransmit | Fast Recovery | internal flavour |
|---|---|---|
| Enabled | Reno | Reno |
| Enabled | New Reno | New Reno |
| Enabled | Disabled | Tahoe |
| Disabled | Reno or New Reno | Reno (forced; a log entry "Reno requires Tahoe" is written) |
| Disabled | Disabled | Basic (no fast retransmit, timeout-only loss recovery) |

If SACK ends up negotiated and the flavour is Basic or Tahoe, the flavour is forced to Reno (log entry). After a passive reset the flavour is re-derived. `[conn.c]`

---

## 5. `tcp_conn_v3` — algorithms `[conn.c]` (RFC references for comparison)

### 5.1 Segment arrival: classification tests (RFC 793 §3.9 order)

For a SEG_ARRIVAL in SYN_RCVD, ESTAB, FINWAIT1/2, CLOSING, CLOSE_WAIT, LAST_ACK, TIME_WAIT the exit executive applies, in order, the sequence test, the RST test, the SYN test, the ACK test; only if all pass is data queued and FIN processed.

**Sequence test** (also writes `Received Segment Sequence Number`, `Segment Delay` statistics and clears the "fast retransmit happened" flag): if SYN is present, pretend it is not (seq+1, len−1). Acceptable when: SEG.SEQ in [RCV.NXT, RCV.NXT+RCV.WND); or len = 0, RCV.WND = 0 and SEG.SEQ = RCV.NXT; or len > 0 and the last byte is inside the window; or len = 1 and SEG.SEQ = RCV.NXT (window probe); or our FIN is pending and RCV.NXT = SEG.SEQ + len; or our FIN is pending and RCV.NXT = SEG.SEQ + 1. Otherwise: schedule an ACK (duplicate ACK), and — when RCV.WND = 0 and SEG.SEQ = RCV.NXT — still run the RST, SYN and ACK tests so that control information in a window probe is honoured; return "reject". Note the window right edge test uses `RCV.NXT + RCV.WND` with RCV.WND as last advertised (not shrunk by scaling). The send-window update that follows the ACK test has exactly the two RFC 793 clauses (`SND.WL1 < SEG.SEQ`, or `SND.WL1 = SEG.SEQ` and `SND.WL2 ≤ SEG.ACK`) and no "accept anything while SND.WND is 0" escape: a zero window is re-opened by the next in-order segment, which the persist probe elicits `(port)`.

**RST test**: RST set → event ABORT_NO_RST, write `TCP.Connection Aborts (RST Rcvd)` +1, stop.

**SYN test**: SYN set and SEG.SEQ ≠ IRS → ABORT_NO_RST (an in-window SYN aborts, no RST sent, deviating from RFC 5961); SYN set with SEG.SEQ = IRS → strip the SYN (seq+1, len−1) and continue.

**ACK test** (also used from SYN_SENT after a SYN-ACK): no ACK bit → reject. Record `Received Segment Ack Number`. Run ECN processing (5.9). Then:

- SEG.ACK < SND.UNA (old duplicate): reset `dup_ack_cnt` unless fast retransmit already fired; accept the segment only if it carries data.
- SEG.ACK = SND.UNA: if the segment carries data and timestamps are on, process the timestamp. If it carries data or a changed window (`SEG.WND << snd_scale ≠ SND.WND`): process any SACK option, reset `dup_ack_cnt` (unless FR already fired) — not counted as a duplicate.
  "Carries data" here is `data_len > 0` in **sequence space** (payload plus the FIN; the SYN has
  already been stripped by the SYN test), so a FIN-only segment takes this branch and is accepted
  `(port)`. Treating it as a payload-byte count instead makes a receiver drop the peer's FIN as a
  pure duplicate ACK, so the FIN is never acknowledged and the peer retransmits it until its
  attempt limit. Otherwise (pure duplicate) if SND.MAX > SND.UNA: `dup_ack_cnt++`, process SACK option, run fast-retransmit/recovery (5.8), accept; else reject.
- SEG.ACK > max(SND.NXT, SND.MAX): schedule an ACK, log, reject.
- SEG.ACK > SND.UNA (new data acknowledged): flush acknowledged bytes from the unacknowledged buffer (detecting ACK of our FIN: if `fin_sent` and SEG.ACK > `snd_fin_seq`, the event becomes RCV_ACK_OF_FIN and `fin_acked` is set), `SND.UNA = SEG.ACK`, pull `SND.NXT` up to `SND.UNA` if it fell behind, if everything is acknowledged set `SND.NXT = SND.MAX`, clear the urgent pointer when passed, write `Flight Size`; New Reno partial-ACK retransmission (5.8) if in recovery; RTT update (timestamps or Karn rules, 5.5); SACK option processing and scoreboard update (5.8); `cwnd` update (5.7); `dup_ack_cnt = 0`; retransmission timer reset (5.6).
- Window update when SND.WL1 < SEG.SEQ, or SND.WL1 = SEG.SEQ and SND.WL2 ≤ SEG.ACK: `SND.WND = SEG.WND << snd_scale`, WL1/WL2 updated, `Remote Receive Window Size` written, pending persist timer cancelled.
- If SND.UNA = SND.MAX and SND.WND = 0 and no persist timer pending: start the persist timer (5.6).

ACK-of-SYN detection (used in SYN_SENT and SYN_RCVD): an ACK with ISS < SEG.ACK ≤ SND.NXT while SND.UNA = ISS advances SND.UNA by one and sets `syn_acked`.

**MSS auto-assignment**: when `Maximum Segment Size` is the auto sentinel, at the first SYN (sent or received) the MSS is set from the MTU of the node's *first* IP interface: MTU − (20 + 20) for IPv4, MTU − (40 + 20) for IPv6; 1460 if no IP module; error if no interfaces. Receive buffer and initial window are then recomputed and `cwnd` reset to the initial window.

**Option negotiation on SYN reception** (LISTEN gets a SYN; SYN_SENT gets a SYN or SYN-ACK):

- `IRS = SEG.SEQ`; `RCV.NXT = rcv_buf_seq = IRS + 1`; `syn_rcvd = 1`.
- ECN: a passive side configured Enabled or Passive accepts ECN if the SYN carries both ECE and CWR; an active side that sent ECE+CWR keeps ECN only if the SYN-ACK carries ECE.
- Listener: hand the application a `tcp_open_ind`/`tcp_open_ind_inet` (forced remote interrupt code 5, 9.2) and read back `accept status`; `CONNXN_REJECT` → send RST (seq = SND.NXT), event NONE (stay in LISTEN). The active side does not send an open indication (the call is commented out; BGP ports never get one).
- Window scaling: a side configured Enabled/Passive reads the peer's `Window Scaling Option` (clamped to 14) and marks scaling enabled; otherwise disabled. If scaling is disabled and `rcv_buff > 65535` the buffer is truncated to 65535 (log); if enabled and > 1 073 725 440 truncated to that. `RCV.WND = rcv_buff`; `ssthresh = 65535` (or the large constant when scaling is on). Before the first SYN of an active open, every option configured Passive is downgraded to Disabled.
- MSS option: `snd_mss = min(peer MSS, own MSS)`; with an explicit receive buffer additionally `snd_mss ≤ rcv_buff`; then the receive-buffer architecture adjustment (`Windows Based`: round up to an *even* multiple of MSS; `Solaris Based`: round up to a multiple of MSS; `None`: unchanged). With `Receive Buffer = Default`, `rcv_buff = min(4·MSS, 65535)` instead.
- Timestamps: both sides Enabled/Passive and the SYN carries the option → enabled; otherwise disabled on this connection.
- SACK: configured Enabled/Passive and the SYN carries `SACK-Permitted Option` → enabled, `sack_permit_rcvd`; the flavour is forced to Reno if it was Basic/Tahoe; otherwise disabled.
- SND.WND from the SYN's window field (unscaled); `Remote Receive Window Size` written.
- Data in a SYN is queued (len−1 for the SYN).
- If the negotiated `SND.WND < 2·MSS` and `max_ack_delay > 0` (and not a BGP port) a "small receive window" diagnostic is queued for the end-of-run log.
- Final steps once the handshake completes (ESTAB entry or SYN-ACK received): `snd_scale/rcv_scale` become effective only if the scale option was both sent and received; SACK bookkeeping (scoreboard, SACK list) is allocated only if the permitted option was both sent and received; the first ACK of a SYN-ACK is scheduled through the delayed-ACK timer *at the current time* (i.e. an immediate separate event, so it cannot piggyback).

In SYN_SENT a segment is first validated: an ACK that does not cover [ISS+1, SND.NXT] is answered with a RST (seq = SEG.ACK) unless the segment is itself a RST (dropped); a valid ACK+RST aborts the connection (event ABORT); a RST without ACK is dropped; a non-SYN segment is dropped.

### 5.2 Send path

Data arrives from the application as whole packets (SEND). A zero-size packet is a fatal model error; a packet whose bit size is not a multiple of 8 is padded up to the next byte; the packet is stamped and appended to the unsent (segmentation) buffer. URG sets `SND.UP` to the last byte of the buffer (RFC 1122 interpretation). A SEND whose flags include FIN behaves like SEND followed by CLOSE (in LISTEN/SYN_SENT a FIN-flagged SEND is turned into CLOSE and the packet destroyed).

`process send buffers` (run on entry to ESTAB/FINWAIT1/CLOSING/CLOSE_WAIT/LAST_ACK, i.e. after every event in those states):

1. If a fast retransmission was just performed by this event, send nothing more.
2. If in SACK recovery: while the scoreboard says more retransmission is needed and the pipe allows, retransmit holes (5.8). Else if SND.NXT < SND.MAX (go-back-N after a timeout): retransmit from the unacknowledged buffer.
3. If our FIN has been sent, send no new data.
4. If SND.NXT ≥ SND.MAX: take new segments from the unsent buffer while `next segment size > 0` (5.3); each new segment: PSH if it empties the unsent buffer, URG if inside urgent data, ECT requested from IP, copied into the unacknowledged buffer, RTT measurement started if none active (`rtt_seq = SND.NXT` before sending, `rtt_base_time = now`), idle restart check (if SND.NXT = SND.UNA and now − last send > `current_rto`: `ssthresh = max(cwnd, ssthresh)`, `cwnd = initial window`), `last_snd_time = now`, SND.MAX advanced, `Flight Size` written, pipe += len in SACK recovery. After the loop, if the FIN is due (`SND.NXT = snd_fin_seq`, not yet sent) send a FIN-only segment and set SND.MAX accordingly. If anything was sent, make sure a retransmission timer is running.
5. Send-delay statistics: if the unsent buffer shrank, write `Send Delay (RCV-WND)` / `Send Delay (CWND)` for stopwatches that were running and restart whichever limit now applies (`cwnd < SND.WND` → CWND stopwatch; `cwnd > SND.WND` → RCV-WND; equal → both).

### 5.3 Segment size decision (`next segment size`)

With `avail = (SND.UNA + min(SND.WND, cwnd)) − SND.NXT` (0 if negative) and `buf` = bytes in the unsent buffer:

- fast retransmission in progress → MSS;
- SACK recovery with data waiting: 0 if `cwnd ≤ pipe` or `SND.WND ≤ SND.MAX − SND.UNA`; else `min(cwnd − pipe, SND.WND − flight)`, MSS if that is ≥ MSS, else that amount unless `buf` exceeds it (then 0: receiver-SWS avoidance);
- otherwise: `buf = 0` → 0; if `avail < MSS` and `buf > avail` → 0 (sender SWS avoidance, RFC 1122); if `avail ≥ MSS` and `buf ≥ MSS` → MSS; else Nagle: with `Enabled` and SND.NXT > SND.UNA, or with `Per-Send` and unacknowledged data existed when this send round started → 0 (and start the Nagle stopwatch; `Send Delay (Nagle's)` is written when data finally goes); else `min(avail, buf)`.
- Finally the option overhead for this segment (12 bytes if timestamps; 2 + 8·blocks if a SACK option will be attached because out-of-order data is held, blocks ≤ 4 or ≤ 3 with timestamps; on a SYN additionally 4 for MSS and 4 for window scale) is subtracted when `size + options > MSS`.

The aggregate variant used for retransmission sizing (`total sendable`) computes `avail` the same way, applies the Nagle rule, and subtracts `ceil(avail/MSS) · options` (returns 0 if options alone exceed `avail`).

### 5.4 Receive path and acknowledgements

`segment receive` (states LISTEN/SYN_SENT/SYN_RCVD/ESTAB/FINWAIT1/FINWAIT2; CLOSING, CLOSE_WAIT, LAST_ACK, TIME_WAIT ignore payload): URG updates `RCV.UP`; FIN: `len−1`, remember `rcv_fin_seq = SEG.SEQ + len`. Data:

- In sequence (SEG.SEQ ≤ RCV.NXT): PSH marks a packet boundary. Overlap (SEG.SEQ < RCV.NXT) is clipped through a scratch resegmentation buffer; fully redundant data triggers an immediate pure ACK. The clip is what keeps the delivered prefix below RCV.NXT: an application packet whose last byte lies at or below the old RCV.NXT was complete before this segment arrived and must not enter the reassembly buffer a second time, or it is handed to the application twice and the reassembly occupancy (an unsigned sequence difference) underflows `(port)`. New bytes are inserted into the reassembly buffer; `RCV.NXT = rcv_buf_seq + bytes in reassembly buffer`. Then the out-of-order list (sorted by sequence) is drained: records now entirely below RCV.NXT are destroyed, partially overlapping ones clipped and appended. If draining advanced RCV.NXT beyond what the in-sequence segment alone gave (a hole was filled), an immediate ACK is sent (RFC 2581 §4.2). If SACK is in use, blocks now covered by RCV.NXT are dropped from the SACK list (a block only partly covered means the local side reneged — it is dropped too).
- Out of order: stored in the sorted list unless an existing record already covers the whole range (then dropped); an overlapping record keeps the application packets it already holds, so no packet is reassembled twice `(port)`; a SACK block [SEG.SEQ, SEG.SEQ+len) is pushed at the head of the SACK list, merging any overlapping/touching older blocks; an immediate pure ACK is sent (RFC 2001 fast-retransmit trigger).
- Window advertisement after data arrival (`Receive Buffer Usage Threshold` = T): T = 0 → `RCV.WND = rcv_buff` (constant window; data is assumed consumed instantly). T = −1 → window right edge frozen: `RCV.WND −= (RCV.NXT − old RCV.NXT)`, floor 0 (not reachable from the GUI symbol map; keep for parity). Otherwise (receiver SWS avoidance, RFC 1122): with `used` = bytes in the reassembly buffer and `limit = floor(rcv_buff · T)`: if `rcv_buff > used`, `free = rcv_buff − (used mod limit)`; `RCV.WND = free` if `free ≥ min(rcv_buff/2, MSS)` else 0; if the buffer is full but holds no complete packet `RCV.WND = MSS`; else 0.
- If RCV.NXT advanced, `ack_needed = true`.

FIN processing: when `rcv_fin_valid` and `rcv_fin_seq = RCV.NXT` (everything before the FIN received): `RCV.NXT++`, `ack_needed`, and the event becomes RCV_FIN (or RCV_FIN_ACK_OF_FIN / RCV_FIN_ACK_OF_SYN if the same segment also acknowledged our FIN / SYN). In ESTAB the FIN's ACK is left to the arc action (SEND_ACK) rather than the generic ACK scheduling.

Delivery to the application (`deliver received data`, run on entry to ESTAB/FINWAIT1/FINWAIT2/CLOSING/CLOSE_WAIT and on RECEIVE in CLOSE_WAIT): while the reassembly buffer holds a complete application packet and (`num_pks_req > 0` or urgent data pending): remove the packet, write `TCP.Delay (sec)` (local and global) = now − packet stamp time (stamped when the sender's TCP received it from its application), per-connection `Delay`, `Traffic Received` (bytes, packets, and the /sec pairs with the extra 0.0 samples) both node-level and per-connection; `urgent` if `RCV.UP ≥ rcv_buf_seq`; `rcv_buf_seq += bytes`; `num_pks_req--`. Packets in a batch are sent quietly except the last one (or when the request count hits zero), which goes with an installed `tcp_status_ind` ICI {`conn_id`, `status = SEG_FWD` (1), `urgent`, `packet count` = packets delivered in this batch} on the connection's application stream (`strm_index`). PSH is *not* used for delivery: a packet is deliverable as soon as it is complete in the reassembly buffer. Afterwards the window is recomputed as above (T = −1: `RCV.WND += delivered bytes`).

RECEIVE command: `num_pks_req += num_pks` (a credit counter; TPAL always sends 1 and re-arms after each delivery).

ACK scheduling (`ack_needed` must be set, then cleared):

- `Clock Based` (Purely_Timer_Based): if no delayed-ACK timer is pending, with `max_ack_delay = 0` send a pure ACK immediately; else schedule it at the next tick of the fast timer: `t = ceil(now / D) · D`, and if that is within 1 ms of now, `t = now + D` (D = `Maximum ACK Delay`). The timer therefore fires on a fixed grid aligned to simulation time zero, so the delay is uniformly spread over (0, D].
- `Segment/Clock Based`: `segments since last ACK++`; if it equals `Maximum ACK Segments` send a pure ACK now and cancel the timer, else fall back to the clock-based scheduling. Any data segment sent resets the counter and cancels the timer; a timer expiry also resets the counter.
- Any outgoing segment with ACK cancels a pending delayed-ACK timer; a pure ACK carries `ack = RCV.NXT` (or `IRS+1` before establishment), the current `RCV.WND >> rcv_scale`, a SACK option if out-of-order data is held, and a timestamp option if negotiated.

### 5.5 RTT and RTO estimation (Jacobson/Karn)

A measurement is started (`rtt_active`, `rtt_seq`, `rtt_base_time`) by the **data-send path** when
a segment is built and no measurement is running; `rtt_seq` is the segment's first byte (the
measurement is set up before the send advances the sequence variables). The retransmission-timeout
path does not start one, so after a timeout the next measurement begins with the next segment the
send path builds `(port)`. When an ACK with SEG.ACK > `rtt_seq` arrives: measured RTT = `now − rtt_base_time` if `Timer Granularity` is Not Used, else `ticks · G` where ticks = number of slow-timer ticks between `ceil(base/G)` and `floor(now/G)` inclusive (0 if none elapsed, 1 if equal, else difference+1). Then

```
err      = rtt − srtt
srtt    += g_rtt · err                      (RTT Gain)
rttvar  += g_dev · (|err| − rttvar)          (Deviation Gain)
rto      = clamp(srtt + k · rttvar, RTO_min, RTO_max)   (RTT Deviation Coefficient)
```

`srtt` is initialised to `Initial RTO / 2`, `rttvar` to 0, `current_rto` to `Initial RTO`. The new `rto` becomes `current_rto` unless Karn's algorithm is enabled (and timestamps are off) and `rtt_seq ≤ max_retrans_seq` (the timed segment was retransmitted) — then the smoothed estimators are still updated but the RTO in use is not.

Two corrections `(port)`: **a SYN is never timed** (`tcp_syn_send` arms the retransmission timer
but starts no measurement), so the first sample of a connection comes from the first data
segment; and the Karn RTO-skip above is **unreachable** in this model, which makes
`Karn's Algorithm` observationally inert: every retransmission path stops a running measurement
(`rtt_active` is cleared when `rtt_seq ≥ SND.UNA`, which always holds for an outstanding timed
segment, *or* when Karn is enabled), and the measurement a go-back-N retransmission restarts is
timed from `SND.NXT` *after* the resent segment, i.e. from `max_retrans_seq + 1`. The attribute's
only observable role is therefore the unconditional stop, which the `rtt_seq ≥ SND.UNA` test
already performs. Statistics: `Retransmission Timeout (seconds)` (when `current_rto` changes), `Segment Round Trip Time (sec)` = `srtt`, `Segment Round Trip Time Deviation` = `rttvar`.

Timestamps (RFC 1323 with the Stevens vol. 2 fix): `ts_recent` is updated from a data segment whose timestamp ≥ `ts_recent` and whose SEG.SEQ ≤ last ACK sent; RTT measured from the echoed value: `start = echo · (ClockTick/1000) + conn_start_time`; our timestamp value = `floor((now − conn_start_time) / (ClockTick/1000))`; every ACK is RTT-measured (no Karn skip, and `rtt_active` is not cleared by a measurement). The initial SYN carries timestamp value `(unsigned) conn_start_time` and echo 0.
There is exactly **one** measurement function, and it quantises every sample: the timestamp
branch only supplies a different *start* time (`echo · tick + conn_start_time` instead of the
send time), after which the elapsed time is counted in slow-timer ticks exactly as above. A
timestamped sample is therefore `ticks(echo · tick + conn_start_time, arrival) · G` and **is** a
multiple of the Timer Granularity `G`; only with `Timer Granularity = Not Used` is it the raw
difference, i.e. the true round trip plus the part of the send time the clock tick rounded away
`(corrected in the review pass; the implementation pass had claimed the opposite)`.

Deviation from RFC 6298: no `rto = srtt + max(G, 4·rttvar)` form, no first-sample special case (`srtt = R/2`), gains and coefficient are attributes; defaults 1/8, 1/4, 4 match Jacobson.

### 5.6 Timers

| timer | set when | expiry behaviour |
|---|---|---|
| retransmission (`retrans`) | after sending SYN/data/FIN if none pending; re-armed on each new ACK while unacknowledged data (or an unACKed FIN) remains; never while a "max retransmission" timer is pending | 5.7 timeout handling |
| max-retransmission (`max_retrans`) | instead of the next retransmission timer when the next attempt would exceed `Maximum Connect/Data Attempts` (attempt+1 > max) or, in interval mode, when the next timeout time minus the first-transmission time would exceed `Maximum Connect/Data Interval` (then scheduled exactly at start + interval) | log, `TCP.Connection Aborts (RST Sent)` +1, send RST (seq = SND.MAX), abort (application `ABORTED`, process destroyed) |
| delayed ACK (`ack`) | 5.4 | send a pure ACK at SND.NXT (SYN re-sent if still unacknowledged) |
| persist | when SND.UNA = SND.MAX and SND.WND = 0 (on ACK processing and on persist expiry) | if unsent data exists: send one byte of new data (URG if applicable), copy it to the unacknowledged buffer, advance SND.MAX, start a retransmission timer; else if no FIN sent and still zero window: re-arm the persist timer. The persist interval is the constant `Persistence Timeout` (no exponential backoff) quantised to the slow timer |
| TIME_WAIT | entering TIME_WAIT, and re-entering it through the default self-loop | event TIMEOUT → CLOSED. Any other FSM event in TIME_WAIT (a segment, a RECEIVE, …) cancels the pending timer in the exit executive and the enter executive of the self-loop schedules a fresh one at `now + 10 s`, so the 2MSL wait is **restarted** by every event, as RFC 793 §3.9 prescribes for a retransmitted FIN. The timer is therefore never left unarmed; only the ABORT* events skip the re-arm because they destroy the process `(fact-check)`. A segment that passes all four tests in TIME_WAIT sets `ack_needed` and schedules an ACK — that is how the retransmitted FIN is answered `(port)` |
| all | cancelled in the termination block and on abort | |

There is **no keepalive timer** in this model: `tcp_conn_v3` has a retransmission, a
max-retransmission, a delayed-ACK, a persist and a TIME_WAIT timer and nothing else (no
occurrence of a keepalive attribute, variable or constant exists in the TCP directory or its
headers) `(port)`.

Slow-timer quantisation (`Timer Granularity` G ≠ Not Used): a timeout of length `T` requested at `now` fires at `ceil((ceil(now/G)·G + T)/G) · G`. With G = Not Used it fires at `now + T`. All timers except the delayed ACK use this; the delayed ACK uses the fast-timer grid of §5.4. `[timer.c]`

Retransmission timer reset on a new ACK: if a retransmission or max-retransmission timer is pending: backoff = 1, attempt counter = 0, transmission start time = +∞, cancel it; then if the unacknowledged buffer is non-empty or a FIN is outstanding (SND.UNA < SND.MAX) and no timer is pending, arm it for `current_rto` from now.

If the surrounding node has failed (`node_failed`), every timer expiry is a no-op (no retransmission, no ACK, no abort).

### 5.7 Retransmission timeout and congestion window

On retransmission-timer expiry (if the node is up): `last_snd_time = now`, `dup_ack_cnt = 0`; if SACK is active the scoreboard is cleared (RFC 2018) and `Selectively ACKed Data` written as 0; log and write `Retransmission Count` (global, node, per-connection) +1; `attempts++`; on the first attempt `transmission_start_time = now − current_rto`; unless New Reno, `snd_recover = SND.MAX`; `ssthresh = max((SND.MAX − SND.UNA)/2, 2·MSS)`, `cwnd = MSS`; take up to one MSS from the head of the unacknowledged buffer (none if empty: SYN or FIN retransmission), stop any RTT measurement if Karn is on or the timed byte is in the resent range; SYN flag if still unacknowledged (len+1); PSH if shorter than MSS or if it is the last MSS-sized segment with an empty unsent buffer; URG if in urgent data; ECT not requested; send at `SND.UNA` and set `SND.NXT = SND.UNA + len`; `max_retrans_seq = SND.NXT − 1`; backoff ×2; `current_rto = min(2·current_rto, RTO_max)`; write `Retransmission Timeout`; compute the next timeout with the slow-timer rule and apply the attempt/interval limit (table above); write send-delay statistics.

Congestion window update on an ACK that advances SND.UNA (`acked` bytes):

1. New Reno in recovery (SND.UNA < `snd_recover`): `cwnd = cwnd − acked + MSS` (partial-window deflation), write statistic, **done** — this is the only early exit. New Reno leaving recovery, i.e. the one ACK that crossed `snd_recover` (`SND.UNA ≥ snd_recover` and `SND.UNA − acked < snd_recover`): `cwnd = min(ssthresh, SND.MAX − SND.UNA + MSS)`, and `snd_recover` is *not* moved.
2. Reno with `dup_ack_cnt ≥ threshold` (first new ACK after fast retransmit): `cwnd = ssthresh`.
   Steps 1 (second half) and 2 **fall through** to step 3, so the same ACK still earns its
   slow-start or congestion-avoidance increment: after a Reno recovery exit the window is
   `ssthresh + MSS²/ssthresh`, not `ssthresh` `(port)`.
3. If the ACK carries ECE: no increase (RFC 3168). Otherwise: slow start if `cwnd < ssthresh`: `cwnd = min(cwnd + MSS, ssthresh)` (note the clamp to ssthresh, one increment per ACK regardless of `acked`); else congestion avoidance (unless SACK recovery has not ended, i.e. `recovery_end > SEG.ACK`): `cwnd += MSS·MSS / cwnd` (integer), and if that added nothing, `cwnd += 1` byte (RFC 2581 note).
4. Write `Congestion Window Size (bytes)`.

### 5.8 Fast retransmit / fast recovery / SACK

On the `n`-th consecutive pure duplicate ACK with `n = Duplicate ACK Threshold` and flavour ≠ Basic:

- With SACK permitted: if the scoreboard is empty a warning is traced and recovery proceeds as without SACK; if `recovery_end ≤ SEG.ACK` (no SACK recovery in progress) set `recovery_end = SND.MAX` (SND.MAX − 1 if our FIN has been sent), `last_retran_end = SND.UNA`, mark fast retransmit, and perform the fast retransmission; else keep the ongoing SACK recovery (nothing retransmitted now).
- Without SACK: New Reno already in recovery (SEG.ACK < `snd_recover`) → only `cwnd += MSS`; else perform the fast retransmission.

On duplicate ACKs beyond the threshold with Reno/New Reno and not in SACK recovery: `cwnd += MSS` (window inflation). Statistic written each time.

Fast retransmission: New Reno sets `snd_recover = SND.MAX` on entry, and **every** flavour sets `snd_recover = SND.MAX` again just before the retransmission, because `snd_recover` doubles as the cache of "the last byte sent" for the ECN once-per-window rule of §5.9 `(port)`; log + `Retransmission Count`; stop RTT timing; `ssthresh = max((SND.MAX − SND.UNA)/2, 2·MSS)`, rounded down to a multiple of MSS when `Segment Send Threshold = MSS Boundary`; in SACK recovery initialise `pipe` from the `Segment Send Threshold` attribute (base default `MSS Boundary`, so this is the branch a default SACK node takes): `MSS Boundary` → `(SND.NXT − SND.UNA) − MSS·dup_ack_cnt − MSS`; `Byte Boundary` → `(SND.NXT − SND.UNA) − SACKed bytes − size of the presumed-lost segment`, where that size is MSS, or the gap `first SACK block start − SND.UNA` when that gap is smaller than MSS (and MSS again when the scoreboard is empty); floor 0; temporarily `SND.NXT = SND.UNA`, `cwnd = MSS`, `snd_recover = SND.MAX`; retransmit one segment from the unacknowledged buffer (5.2 step 2 machinery, exactly one MSS); then Reno/New Reno: restore `SND.NXT = max(SND.NXT, old SND.NXT)`, `cwnd = ssthresh`, and if not in SACK recovery `cwnd += dup_ack_cnt · MSS`; Tahoe: `cwnd = MSS` (slow start restarts, SND.NXT stays at the retransmitted point → go-back-N). Reset the retransmission timer; `max_retrans_seq = SND.UNA + len − 1`; write send-delay statistics.

New Reno partial ACK (ACK advancing SND.UNA while SND.UNA < `snd_recover`): retransmit exactly the first unacknowledged segment (temporarily `SND.NXT = SND.UNA`, `cwnd = MSS`, then restore both), `dup_ack_cnt = 0`, stop RTT timing, update `max_retrans_seq`.

SACK sender side (scoreboard): entries {start, end, retran_end} sorted by sequence; `recovery_end`, `last_retran_end`, `more_retran`. A received SACK option (up to 4 blocks) adds new blocks (ignoring invalid ranges and anything ≤ SND.UNA), merges overlaps, and — while in recovery (SND.UNA < `recovery_end`) — decrements `pipe` by newly SACKed bytes. A new cumulative ACK: if `dup_ack_cnt > threshold` and SEG.ACK ≥ `recovery_end` the scoreboard is cleared (recovery over); else `pipe` is decremented by `2·acked` if the ACK is within the retransmitted range (`last_retran_end ≥ SEG.ACK`: both the original and the retransmission left the pipe), otherwise by `acked + (last_retran_end − old SND.UNA)`; then every entry the ACK fully covers is removed and `pipe` is **credited back** its size, and a second time if `last_retran_end ≥ entry.end` — without that credit the SACKed bytes are taken out of the pipe twice and the estimate sinks below the real flight size `(port)`; while removing entries, `last_retran_end` is advanced to SEG.ACK whenever the ACK reaches it, and `more_retran` is set again if entries remain; the first entry the ACK does not reach has its `retran_end` raised to SEG.ACK; an ACK ending inside a block means the receiver reneged → scoreboard cleared. A scoreboard clear (timeout, reneging, recovery over) resets `recovery_end` and `last_retran_end` to SND.UNA and clears `more_retran`. Retransmission selection: the first hole `[entry.retran_end, entry.start)` not yet retransmitted, limited to the sendable size; `last_retran_end` is **set** to that hole's end (not raised to the maximum); `pipe += retransmitted bytes`; `more_retran` cleared when the last hole before `recovery_end` has been sent. Independently of any SACK option, every segment processed while SACK is permitted raises `recovery_end` to SEG.ACK if it is below it; this keeps `recovery_end` from falling 2^31 behind SND.UNA, which after a sequence wrap would read as "SACK recovery in progress" with an empty scoreboard `(port)`. Data retransmitted via the scoreboard is sent at the hole's sequence number without moving SND.NXT; SACK recovery also pulls new data from the unsent buffer when `cwnd − pipe` allows (5.3). `Selectively ACKed Data (bytes)` = sum of scoreboard block sizes, written on every SACK/ACK update and set to 0 on a timeout. SACK receiver side: the SACK list holds up to any number of blocks, most recent first; at most 4 (3 with timestamps) are placed in a segment, and the segment's size is increased by 8 bytes per block.

### 5.9 ECN (RFC 3168 subset)

Negotiation: active side with `ECN Capability = Enabled` sets ECE+CWR on its SYN and marks "supported"; the SYN-ACK carries ECE only if the passive side accepted. Data segments are sent with a request to IP to mark ECT (`inet_encap_req.ECN = 1`); pure ACKs and **every** resend of already-sent bytes request non-ECT (`ECN = 0`) — the go-back-N sweep after a timeout included, since a CE mark on a resent segment cannot be told apart from a mark on the original (RFC 3168 §6.1.5) `(port)`. IP reports a CE-marked arrival through `congestion_experienced` in the indication ICI → status bit `Send_ECE` → every outgoing segment carries ECE until a segment with CWR arrives. A CWR does not *clear* `Send_ECE`, it **toggles** it (so a CWR arriving while the bit is already clear would turn ECE on); the ECE reaction is applied before the CWR toggle. Kept verbatim, quirk included — the difference from a plain clear is unreachable, because the ECN processing sits inside the ACK test and a segment carrying a redundant CWR is rejected by the sequence test before it gets there `(port)`. Receiving ECE on an ACK: if SND.UNA > `snd_recover` (no reaction in this window yet): `snd_recover = SND.MAX`, `cwnd = max(cwnd/2, MSS)`, `ssthresh = max((SND.MAX − SND.UNA)/2, 2·MSS)`, set `Send_CWR` so the next data segment carries CWR (cleared once sent); otherwise ignored. An ACK with ECE never grows `cwnd`.

### 5.10 Close, abort, passive reset, destruction

- CLOSE in ESTAB/CLOSE_WAIT → FIN scheduled (SEND_FIN); in SYN_RCVD → FIN scheduled and SYN-ACK resent (RSND_SYN_FIN); in LISTEN/SYN_SENT → CLOSED directly (application still receives `CLOSED` from the termination block). The FIN is sent when both buffers drain; it consumes one sequence number; `Send FIN with Data` (piggyback) allows the FIN flag on the last data segment, otherwise it is always a separate segment. A FIN resent after a timeout reuses the retransmission path.
- ACK of our FIN: `fin_acked`; FINWAIT1 → FINWAIT2 (retransmission timer cancelled on entry).
- TIME_WAIT lasts 10 s measured from the last event processed in TIME_WAIT; a retransmitted peer FIN in TIME_WAIT is ACKed and restarts the 10 s wait `(fact-check)`.
- Sequence-space initialisation: every variable that lives in the send sequence space — SND.UNA/NXT/MAX/END, `snd_recover`, `snd_up`, `snd_wl2`, `max_retrans_seq`, `recovery_end`, `last_retran_end`, `rtt_seq` — is rebased on the ISS wherever an ISS is chosen (`init` for an active open, the LISTEN SEG_ARRIVAL path, the first SYN a passively opened TCB sends, and a passive reset), and the receive-side ones — RCV.NXT, the delivered-prefix pointer, `last_ack_sent`, RCV.UP — on the IRS. None of them may be left at 0: they are all read with modulo-2^32 comparisons, so a 0 that is not a real sequence number reads as "≈2^31 behind" for any ISS above 2^31 and makes urgent data, Karn's algorithm and SACK recovery fire on a connection that has sent nothing `(port)`.
- The two arcs LISTEN → SYN_SENT (`SEND` and `OPEN_ACTIVE`) therefore choose the ISS when the SYN is built. They also need a full address pair: the check lives in the exit executive (it turns the event into ABORT_NO_RST), because the arc action runs before the destination state's enter executive `(port)`. `OPEN_ACTIVE` on an existing connection id does not actually reach the arc — the manager creates a fresh connection process for it (§3.3) — so only the `SEND` arc is reachable.
- Passive reset: a RST received in SYN_RCVD on a passive connection does not destroy the process: `TCP.Active Connection Count` −1 (and the TCB is marked "not counted", so the teardown does not decrement it again — only an active open and a SYN matched to a listener are ever counted, so a listener that never saw a SYN must not produce a lone −1) `(port)`, remote address/port restored to the originally specified (usually wildcard) values, dispatch key re-inserted, all buffers and the out-of-order list recreated, timers cancelled, flavour and variables re-initialised, `state_name = "LISTEN"`, `strm_index = −1` (uninitialised until the application re-opens), `cwnd`, `ssthresh`, RTT variables reset; the application gets `ABORTED` (so TPAL destroys its session and the application re-opens, which re-binds this TCB — §3.3). A RST in SYN_RCVD on an active connection, or in any synchronised state, aborts (ABORT_NO_RST).
- Application ABORT: RST sent in SYN_RCVD/ESTAB/FINWAIT1/FINWAIT2/CLOSE_WAIT (seq = SND.NXT); no RST in LISTEN/SYN_SENT/CLOSING/LAST_ACK/TIME_WAIT.
- Abort/termination: application notified once (`ABORTED` or `CLOSED`); manager notified with `tcp_status_ind` by remote interrupt code 10 (so it removes the TCB); dispatch slot freed; buffers, out-of-order records, SACK memory freed; all timers cancelled; LAN session record freed.

---

## 6. `tcp_conn_tao_v3` differences `[tao.c] [conn.c]`

Same code base; the TAO blocks that are dead in `tcp_conn_v3` are live. 19 states: the 12 above plus `ESTABX`, `SYN_RCVDX`, `FINWAIT1X`, `CLOSINGX`, `SYN_SENTX`, `CLOSE_WAITX`, `LAST_ACKX` (the RFC 1644 "starred" half-synchronised states). Extra events: RCV_SYN_TAO (SYN whose CC option passes the TAO test: cached CC for the peer exists and SEG.CC > cache), RCV_SYN_TAO_FIN, CLOSE_TAO, SEND_CLOSE. Additional transitions (76 transition conditions over 18 states with outgoing arcs in the generated file, against 35 in `tcp_conn_v3`; the extra ones):

LISTEN → ESTABX (RCV_SYN_TAO / SEND_SYN_ACK), LISTEN → CLOSE_WAITX (RCV_SYN_TAO_FIN / SEND_ACK), LISTEN → SYN_SENTX (SEND_CLOSE / SEND_SYN), LISTEN → CLOSE_WAITX (RCV_FIN / SEND_SYN_ACK); SYN_RCVD → SYN_RCVDX (CLOSE_TAO / SEND_FIN); SYN_SENT → SYN_SENTX (CLOSE_TAO / SEND_FIN), SYN_SENT → ESTABX (RCV_SYN_TAO / SEND_SYN_ACK), SYN_SENT → CLOSE_WAITX (RCV_SYN_TAO_FIN / RSND_SYN_ACK); ESTABX → ESTAB (RCV_ACK_OF_SYN), ESTABX → CLOSE_WAIT (RCV_FIN_ACK_OF_SYN / SEND_ACK), ESTABX → CLOSE_WAITX (RCV_FIN / RSND_SYN_ACK), ESTABX → FINWAIT1X (CLOSE / RSND_SYN_FIN); SYN_RCVDX → FINWAIT2 (RCV_ACK_OF_FIN), → FINWAIT1 (RCV_ACK_OF_SYN / SEND_ACK), → CLOSING (RCV_FIN_ACK_OF_SYN / SEND_ACK), → TIME_WAIT (RCV_FIN_ACK_OF_FIN / SEND_ACK); FINWAIT1X → FINWAIT1 (RCV_ACK_OF_SYN / SEND_ACK), → CLOSINGX (RCV_FIN / RSND_SYN_ACK), → CLOSING (RCV_FIN_ACK_OF_SYN / SEND_FIN), → FINWAIT2 (RCV_ACK_OF_FIN), → TIME_WAIT (RCV_FIN_ACK_OF_FIN / SEND_ACK); CLOSINGX → CLOSING (RCV_ACK_OF_SYN / SEND_ACK), → TIME_WAIT (RCV_ACK_OF_FIN); SYN_SENTX → FINWAIT1 (RCV_ACK_OF_SYN / SEND_ACK), → FINWAIT1X (RCV_SYN_TAO / RSND_SYN_ACK), → SYN_RCVDX (RCV_SYN / RSND_SYN_ACK), → CLOSING (RCV_FIN_ACK_OF_SYN / SEND_ACK), → CLOSINGX (RCV_SYN_TAO_FIN / RSND_SYN_ACK), → FINWAIT2 (RCV_ACK_OF_FIN / SEND_ACK), → TIME_WAIT (RCV_FIN_ACK_OF_FIN / SEND_ACK); CLOSE_WAITX → LAST_ACKX (CLOSE / RSND_SYN_FIN), → CLOSE_WAIT (RCV_ACK_OF_SYN); LAST_ACKX → LAST_ACK (RCV_ACK_OF_SYN / SEND_ACK), → CLOSED (RCV_ACK_OF_FIN); each X state has a default self loop.

TAO mechanics (RFC 1644): per-node caches `cache.CC[peer]` and `cache.CCsent[peer]` keyed by the peer address string; connection counter `CCgen` per node starting at 1 (skipping 0); options `CC Option`, `CC_NEW Option`, `CC_ECHO Option` (6 bytes each) on SYN / SYN-ACK / data; a SYN with CC passing the test is accepted into ESTABX immediately (data with the SYN is delivered before the three-way handshake completes); `snd_wnd` is assumed 4096 before the first window is learnt; an early `ESTAB` indication is sent to the application right after the active open. Only needed for 1:1 parity when `Accelerated Open` is Enabled (default Disabled); recommended as a later phase.

---

## 7. Attributes `[mgr.m] [mgr.c]`

All attributes live under the compound `TCP Parameters` (one row). Types: int, double, toggle (int 0/1), enum (int with symbol map), compound. Defaults are the base values of the attribute definition; the node-level default *preset* `Default` overrides some of them (table 7.2). Values decoded from the binary are marked `[mgr.m]`; the meaning column comes from the code `[mgr.c] [conn.c]`.

### 7.1 Attribute table

| attribute | type / unit | base default | symbol map (symbol = value) | meaning |
|---|---|---|---|---|
| Maximum Segment Size | int, bytes | Auto-Assigned (2 147 483 000) | Auto-Assigned=2147483000, 536, ATM=4430, Ethernet=1460, FDDI=4430, Frame Relay=3992, Token Ring (4Mbps)=4424, Token Ring (16Mbps)=16874, WLAN=2264 | own MSS; auto → first IP interface MTU − 40 (IPv4) / − 60 (IPv6) |
| Receive Buffer | int, bytes | 8760 | 8760, 32768, 65535, Default=−1 | reassembly/socket buffer size and basis of the advertised window; −1 → min(4·MSS, 65535) |
| Receive Buffer Adjustment | enum | None (0) | None=0, Windows Based=1, Solaris Based=2 | round the buffer to an even multiple / a multiple of the negotiated MSS |
| Receive Buffer Usage Threshold | double, fraction of RCV BUFF | 0.0 | 0.0, 0.25, 0.5, 0.75, 1.0 | 0 → constant advertised window; else receiver SWS avoidance threshold (§5.4) |
| Delayed ACK Mechanism | enum | Segment/Clock Based (1) | Clock Based=0, Segment/Clock Based=1 | §5.4 |
| Maximum ACK Delay | double, s | 0.200 | 0.001, 0.050, 0.200 (the Solaris 2.6/2.8/2.9 presets additionally store the raw value 0.1, §7.2) | fast-timer period for delayed ACKs; 0 → immediate ACKs (logged) |
| Maximum ACK Segments | int | 2 | 1..5 | segments per ACK in Segment/Clock mode |
| Slow-Start Initial Count | int, MSS | 2 | 1, 2, 4, As defined in RFC-2414=−1 | initial window in segments; −1 → min(4·MSS, max(2·MSS, 4380)) |
| Fast Retransmit | toggle | Disabled (0) | Enabled=1, Disabled=0 | §4.5 |
| Duplicate ACK Threshold | int | 3 | 1, 2, 3 | duplicate ACKs that trigger fast retransmit |
| Fast Recovery | enum | Disabled (0) | Disabled=0, Reno=1, New Reno=2 | §4.5 |
| Window Scaling | enum | Disabled (0) | Enabled=1, Disabled=0, Passive=2 | RFC 1323 window scale option |
| Selective ACK (SACK) | enum | Disabled (0) | Enabled=1, Disabled=0, Passive=2 | RFC 2018 |
| ECN Capability | enum | Disabled (0) | Enabled=1, Disabled=0, Passive=2 | RFC 3168 |
| Segment Send Threshold | toggle | MSS Boundary (0) | Byte Boundary=1, MSS Boundary=0 | rounding of ssthresh after fast retransmit |
| Active Connection Threshold | int | Unlimited (−1) | Unlimited=−1, 8, 16, 32, 64 | maximum concurrent connections with a specified remote port |
| Nagle Algorithm | enum | Disabled (0) | Disabled=0, Enabled=1, Per-Send=2 | §5.3 |
| Karn's Algorithm | toggle | Enabled (1) | Enabled=1, Disabled=0 | §5.5 |
| Timestamp | compound | Disabled | rows: Status ∈ {Enabled=1, Disabled=0, Passive=2}; Clock Tick (ms) default 500, map 1, 10, 200, 500, 1000 | RFC 1323 timestamps and their clock |
| Initial Sequence Number | int | Auto Compute (−1) | Auto Compute=−1, 0 | ISS for all connections of the node. The attribute's own help text says Auto Compute means "random", but the code derives it from simulation time (§4.4) — it is deterministic `[conn.c]` |
| Retransmission Thresholds | compound | Attempts Based | sub-attributes and base defaults (corrected, decoded from the raw bytes): Mode ∈ {Attempts Based=0, Time Based=1} default Attempts Based; Maximum Connect Attempts default 3 (map Not Applicable=−1, 3, 5); Maximum Data Attempts default 6 (map Not Applicable, 3, 5, 6); Maximum Connect Interval default **180.0 s** (map Not Applicable=−1, 180, 300); Maximum Data Interval default **480 s** (map Not Applicable, 300, 480). Preset rows of the compound (each lists only the sub-attributes it overrides): `Attempts Based` = {Connect Interval N/A, Data Interval N/A}; `Time Based` = {Mode Time Based, Connect Attempts N/A, Data Attempts N/A} — the intervals keep their base defaults 180/480; `Windows 2000` = {Connect Attempts 2, Data Attempts 5, both intervals N/A} (Mode stays Attempts Based); `HP-UX 10.x/11.x` = {Mode Time Based, both attempts N/A, Connect Interval 75, Data Interval 600} | §5.6 |
| Initial RTO | double, s | 3.0 | 0.5, 1.0, 2.0, 3.0 | first RTO and `srtt` seed (RTO/2) |
| Minimum RTO | double, s | 1.0 | 0.25, 0.5, 1.0, 1.5 | RTO floor |
| Maximum RTO | double, s | 64 | 30, 64, 120, 240 | RTO ceiling (also for backoff) |
| RTT Gain | double | 0.125 | 0.1, 0.125, 0.15, 0.2 | g for srtt |
| Deviation Gain | double | 0.25 | 0.1, 0.25, 0.4 | g for rttvar |
| RTT Deviation Coefficient | double | 4.0 | 2.0, 4.0, 6.0 | k |
| Timer Granularity | double, s | 0.5 | Not Used=−1, 0.2, 0.5, 1.0 | slow-timer tick for all timers except the delayed ACK |
| Persistence Timeout | double, s | 1.0 | 0.5, 1.0, 5.0, 60.0 | persist interval |
| Connection Information | toggle | Do Not Print | Print, Do Not Print | end-of-run table of connections to stdout |
| Acceleration | compound | Disabled | rows: Accelerated Open {Disabled=0, Enabled=1}, Send Data with SYN, Send FIN with Data {Disabled=0, Enabled=1}, Early ESTAB Indication (only `Accelerated Open` and `Send FIN with Data` are read by the code) | T/TCP |
| Version/Flavor | string, read-only | Unspecified | — | label only; no behavioural effect |

A compound attribute's value is a **complete row set**: selecting a `Retransmission Thresholds`
preset starts from that compound's base defaults (Attempts Based, 3/6 attempts, 180/480 s
intervals) and then applies the preset's own rows — it does not merge with the row set that was
there before `(port)`. Otherwise `Time Based` applied after the `Default` preset (which blanks
both intervals) would leave the attempt counts *and* the intervals blank, and such a connection
would retransmit for ever.

Attribute read failures abort the simulation with "Unable to get … attribute". A node whose `rcv_buff · (1 − T) < MSS` (with explicit MSS) gets a "possible slow data transfer" log entry at init. `[mgr.c]`

### 7.2 `TCP Parameters` presets (symbol map of the compound) `[mgr.m]`

Each preset is the base table of §7.1 with exactly the listed overrides (corrected; every row fully decoded, the override count in brackets is the row count stored in the file). `Version/Flavor` is a cosmetic label that most presets also set to their own name (the HP-UX row stores the label `HP-UX 10.x.11.x`, with a dot — keep it for 1:1 output).

| preset | overrides |
|---|---|
| Default [6] | Receive Buffer 8760, Receive Buffer Adjustment None, Fast Retransmit Enabled, Fast Recovery Reno, Selective ACK (SACK) Disabled, Retransmission Thresholds = `Attempts Based`. The effective default node is therefore "Reno" |
| Tahoe [3] | Version/Flavor, Fast Retransmit Enabled, Retransmission Thresholds = `Attempts Based` (Fast Recovery stays Disabled) |
| Reno [4] | Version/Flavor, Fast Retransmit Enabled, Fast Recovery Reno, Retransmission Thresholds = `Attempts Based` |
| New Reno [3] | Version/Flavor, Fast Retransmit Enabled, Fast Recovery New Reno |
| SACK [4] | Version/Flavor, Fast Retransmit Enabled, Fast Recovery Reno, Selective ACK (SACK) Enabled |
| NT (3.5/4.0) [7] | Version/Flavor, Receive Buffer Adjustment Windows Based, Slow-Start Initial Count 2, Nagle Algorithm Enabled, Karn's Algorithm Enabled, Initial RTO 3.0, Minimum RTO 0.5 (Fast Retransmit stays Disabled → flavour Basic) |
| Windows 98 [9] | Version/Flavor, Windows Based, Slow-Start Initial Count 1, Fast Retransmit Enabled, Fast Recovery Reno, Window Scaling Enabled, SACK Enabled, Initial RTO 3.0, Minimum RTO 0.5 |
| Windows 2000 [11] | Version/Flavor, Receive Buffer 16384, Windows Based, Slow-Start Initial Count 2, Fast Retransmit Enabled, Duplicate ACK Threshold 2, Fast Recovery Reno, SACK Enabled, Timestamp Disabled, Retransmission Thresholds = `Windows 2000` (2 connect / 5 data attempts), Minimum RTO 0.5 |
| Windows XP [8] | Version/Flavor, Receive Buffer 16384, Windows Based, Slow-Start Initial Count 1, Fast Retransmit Enabled, Duplicate ACK Threshold 2, Fast Recovery Reno, SACK Enabled (no Timestamp/threshold/RTO overrides) |
| Solaris 2.6 [12] | Version/Flavor, Receive Buffer 8192, Solaris Based, Maximum ACK Delay **0.1** (a raw double `0x3FB999999999999A`, outside the attribute's symbol map) `(fact-check)`, Fast Retransmit Enabled, Fast Recovery Reno, Window Scaling Passive, Timestamp Passive, Retransmission Thresholds = {Time Based, attempts N/A, Connect Interval 240 (Data Interval keeps 480)}, Initial RTO 0.5, Minimum RTO 0.2, Maximum RTO 240 |
| Solaris 2.7 [13] | as Solaris 2.6 plus Selective ACK (SACK) Passive, but with Maximum ACK Delay **0.05** (stored as the symbol `0.050`) `(fact-check)` |
| Solaris 2.8 [13] | Version/Flavor, Receive Buffer 24576, Solaris Based, Maximum ACK Delay **0.1** (raw double, as in Solaris 2.6) `(fact-check)`, Slow-Start Initial Count 4, Fast Retransmit Enabled, Fast Recovery Reno, Window Scaling Passive, SACK Enabled, Timestamp Passive, Retransmission Thresholds = {Time Based, attempts N/A, Connect Interval 240}, Minimum RTO 0.4, Maximum RTO 60 (Initial RTO keeps 3.0) |
| Solaris 2.9 [14] | as Solaris 2.8 (including Maximum ACK Delay 0.1) with Receive Buffer 49152, ECN Capability Passive, Connect Interval 480 |
| HP-UX 10.x/11.x [12] | Version/Flavor, Receive Buffer 32768, Maximum ACK Delay 0.05, Slow-Start Initial Count As defined in RFC-2414, Fast Retransmit Enabled, Fast Recovery Reno, SACK Passive, Timestamp Passive, Retransmission Thresholds = `HP-UX 10.x/11.x` (Time Based 75/600), Initial RTO 0.5, Minimum RTO 0.5, Maximum RTO 60 |
| Full-Featured [12] | Receive Buffer Adjustment "As Specified" (a label outside the enum map {None, Windows Based, Solaris Based}; see §15 — the integer stored next to *any* symbolic value in a preset row is 0, also next to `Solaris Based`, so it carries no information about the resolved value) `(fact-check)`, Slow-Start As defined in RFC-2414, Fast Retransmit Enabled, Fast Recovery Reno, Window Scaling Enabled, SACK Enabled, ECN Capability Enabled, Nagle Algorithm Enabled, Timestamp Enabled, Retransmission Thresholds = `Attempts Based`, Initial RTO 1.0, Minimum RTO 0.5 |

Anything not listed in a row keeps the §7.1 base default (for example every Windows preset keeps Receive Buffer Usage Threshold 0.0 and Maximum ACK Delay 0.2, every Solaris preset keeps Maximum Data Interval 480).

Encoding note for the attribute loader `[mgr.m]` `(fact-check)`: a preset cell holds *either* a symbol string (resolved through the attribute's symbol map at load time; the integer stored before the string is always 0 and must be ignored) *or* a raw value (an int followed by −1, or an IEEE-754 double followed by −1). Raw values need not appear in the symbol map: the Solaris 2.6/2.8/2.9 `Maximum ACK Delay` of 0.1 s is such a case (the map lists only 0.001, 0.050, 0.200), and the per-attribute base default is itself stored as a symbol string (e.g. `180` for `Maximum Connect Interval`, `8760` for `Receive Buffer`), so a symbol map that maps a numeric label to its number is required even for plain numeric attributes.

---

## 8. Packet formats `[pk] [seg.h] [segsup.c] [conn.c]`

### 8.1 `tcp_seg_v2`

| field | kind | declared size (bits) | content |
|---|---|---|---|
| `fields` | structure | 160 | the 20-byte header as one C structure: `src_port` (16), `dest_port` (16), `seq_num` (32), `ack_num` (32), `data_len` (header length nibble in reality; **the model stores the segment's sequence-space length** — data bytes plus 1 for SYN and 1 for FIN), `flags` (8: CWR ECE URG ACK PSH RST SYN FIN), `rcv_win` (16, already shifted by the scale factor), `urgent_pointer` (16), checksum (size only), plus two simulation-only keys `local_key`, `remote_key` (not part of the wire size) |
| `MSS Option` | int | 32 | own MSS, set on every SYN |
| `SACK-Permitted Option` | int | 32 | 1 when sent on a SYN |
| `Window Scaling Option` | int | 32 | requested receive scale (0..14) |
| `SACK Option` | structure | 16 | {count, array of 2·count sequence numbers}; the segment's total size is increased by 64 bits per block when attached |
| `CC Option`, `CC_NEW Option`, `CC_ECHO Option` | int | 48 each | T/TCP connection counts |
| `Timestamp Option` | structure | 96 | {timestamp value (32), echo reply (32)} |
| `data` | packet | inherited | the encapsulated application packet (or a segment cut from it) |

Field defaults are "unset". Sizing rule (corrected; `[doc.pk]`): the kernel defines a packet's total size as its bulk size plus the sizes of the fields that are currently **set**; an unset field contributes nothing, and a `packet`-typed field with inherited size contributes the total size of the packet it holds. Hence a `tcp_seg_v2` on the wire weighs:

| segment | bytes (header part) |
|---|---|
| any segment: `fields` always set | 20 |
| + `MSS Option` (every SYN) | +4 |
| + `Window Scaling Option` (SYN, when configured) | +4 |
| + `SACK-Permitted Option` (SYN, when configured) | +4 |
| + `Timestamp Option` (every segment once negotiated) | +12 |
| + `SACK Option` (ACK carrying blocks) | +2 + 8 per block (the structure field is 16 bits; the model adds 64 bits per block explicitly) `[conn.c]` |
| + each `CC*` option (T/TCP only) | +6 |
| + `data` | the encapsulated packet's total size (byte-padded, §5.2) |

So a pure ACK is 20 bytes, a plain SYN 24 bytes, a SYN with window scaling, SACK-permitted and timestamps 44 bytes, and a full-MSS data segment on an option-less connection is 20 + MSS bytes. These numbers match the per-option byte costs the sender subtracts from the MSS when it sizes a segment (§5.3), which is why the model never calls the size KPs for options other than SACK blocks. The IP layer then wraps the segment's total size in a 20-byte IPv4 header (`[ipenc.c]`). Acceptance test T-01 checks these values.

Segment delay statistics use the packet creation stamp (`op_pk_stamp`) set by the sending TCP; the application-level delay uses the stamp placed on the application packet when TCP received it.

Two representation notes for our port (`sim/modules/tcp/src/formats.cpp`): our packet module
sizes a packet from its *format* rather than from which fields were written, so `tcp_seg_v2`
carries an extra `set_options` bitmask naming the option fields that are set and the segment's
own size is written explicitly as (20 + options + data) bytes; and the application packets whose
last byte a segment carries travel in a chain of `tcp_data_v1` records hanging off the `data`
field (each record holds the packet and the sequence number just past it), which is how the
receiver can hand the original packet — with its creation stamp — to its application after
reassembly. Neither is visible on the wire or in a statistic.

### 8.2 `udp_dgram_v2` `[pk] [udp.c]`

| field | kind | size (bits) | content |
|---|---|---|---|
| `fields` | structure | 64 | `src_port`, `dest_port`, `length` (= 8 + payload bytes), `checksum` (size only) |
| `data` | packet | inherited | encapsulated payload; payload > 65527 bytes is dropped with a log |

---

## 9. ICIs and interrupts between layers `[ici] [mgr.c] [conn.c] [api.c]`

### 9.1 Application/TPAL → TCP: `tcp_command_v3` (installed on a forced remote interrupt whose code is the command, or on the SEND stream)

| field | type | default | written by |
|---|---|---|---|
| `conn_id` | int | 0 | app: 0 for a new OPEN; TCP returns the assigned id (or −1 on failure); app must keep it for later commands |
| `strm_index` | int | 0 | app (0 → TCP derives the stream) |
| `rem_addr` | structure (InetT_Address*) | — | app |
| `rem_port` | int | −1 | app (−1 for passive open) |
| `local_port` | int | −1 | app (TPAL fills it from the next-available-port) |
| `num_pks` | int | 0 | app, RECEIVE credit |
| `urgent` | int | 0 | legacy urgent flag for SEND |
| `Type of Service` | int | 0 | app (−1 = "as requested by client" on a server) |
| `local_key` | int | — | TCP returns the dispatch key; app sends it back with every command for O(1) lookup |
| `local_addr` | structure | NULL | app (optional source address) |
| `inet_support` | int | — | 1 if the app understands InetT_Address (chooses `tcp_open_ind_inet`) |
| `routing instance` | int | −1 | VRF index |
| `flags` | int | 0 | SEND: FIN (0x01) and/or URG (0x20) |

API wrapper behaviour (`[api.c]`): registration discovers the TCP module of the same node through the process registry, reads the shared next-port pointer and dispatch handle, and the stream index to TCP; `open` creates the ICI on first use, sets `conn_id = 0`, fills ports/addresses/ToS/`inet_support`/`routing instance`, uses the next-available-port when `local_port` is unspecified, installs the ICI and issues a **forced** remote interrupt (so the OPEN completes synchronously and `conn_id` can be read back); RECEIVE/CLOSE/ABORT also use forced remote interrupts; SEND installs the ICI and does a forced packet send on the stream (the `flags` field is set before and cleared after).

### 9.2 TCP → application

- `tcp_status_ind` {`conn_id` (0), `status` (0), `urgent` (0), `ICI type` (2), `packet count` (1)}: installed on data packets sent on the application stream (status 1 = SEG_FWD) and on remote interrupts with code 0 for ESTAB/CLOSED/ABORTED/FIN_RECEIVED. The receiver destroys it. The same ICI format with remote-interrupt code 10 goes from a child to the manager.
  Both of these remote interrupts are **scheduled at the current simulation time**
  (`op_intrpt_schedule_remote (op_sim_time (), …)`), not forced `(port)`: the application and the
  manager see them as their own events. Only the connect request (`tcp_open_ind`, code 5) is a
  forced interrupt, because the connection process reads the application's `accept status` back
  from the ICI.
- `tcp_open_ind` {`conn id`, `rem addr` (int IPv4), `local port`, `accept status` (default 1), `rem port`, `ICI type` (1)} and `tcp_open_ind_inet` (same, `rem addr` as a structure): installed on a **forced** remote interrupt with code 5 to the application when a SYN reaches a listener; the application may set `accept status = 6` to reject. TCP destroys this ICI afterwards.

### 9.3 TCP/UDP ↔ IP

Outgoing: `inet_encap_req` with `dest_addr`, `src_addr` (pointers bound once), `Type of Service`, `vrf_index` (when ≠ −1), `ECN` (1 for data on ECN connections, 0 otherwise); installed, segment sent with a forced send on stream 0, then uninstalled. Incoming ICI from `ip_encap` read by the manager: `src_addr`, `dest_addr`, `interface_received` (freed, unused), `congestion_experienced`, `Type of Service`, `vrf_index`. `[mgr.c] [conn.c]`

### 9.4 UDP ICIs `[ici] [udp.c]`

`udp_command_v3` {`strm_index` 0, `rem_addr` int, `rem_port` −1, `local_port` −1, `status` 0, `connection_class` 0, `Type of Service` 0, `interface received`, `local_minor_port`, `src_addr` (−16843010 = invalid), `inet_support` 0, `src_mac_addr` −1, `incoming_intf_index`, `routing instance` −1}; `udp_command_inet` is the same with address fields as structures (`inet_support` default 1, `incoming_intf_index` −50). Commands: CREATE_PORT = 1, SEND = 2, RECEIVE = 3 (`[udp.h]`); status replies SUCCESS = 1, EADDRINUSE = 2.

### 9.5 TPAL ICIs `[ici] [tpal_api.c]`

- `tpal_req` (application ↔ TPAL, lives for the whole session, destroyed by the application): `Transport ID` (ptr, set by TPAL), `Session ID` (ptr, set by TPAL; NULL = open failed), `flags` (ACTIVE 1, PASSIVE 2, EXPEDITED_DATA 4), `Application ID` (ptr), `Remote Address` (string: TPAL host name, "Random TPAL Host", "Random, Local TPAL Host", "Random, Remote TPAL Host", "Unspecified TPAL Host", "broadcast", "mpls_broadcast" or an IP multicast group), `Service` (string), `Remote Port`, `Local Port`, `Protocol` (string "tcp"/"udp"/…), `Type of Service` (0), `Sess Type` (0), `AAL Type` (5), `RSVP Parameters` (ptr), `Application Type` (−2).
- `tpal_ind` (TPAL → application, one per session): `Session ID`, `Application ID`, `flags`, `Remote Address`, `Remote Port`, `Sess Type`, `Application Type` (−1), `interface received`.
- `tpal_serv_reg`: `Protocol`, `Service Name`, `Port`, `Popularity` (double), `Server Type` (Standalone=0, LLM=1); carried on forced remote interrupt code 4 (SERV_REG) and destroyed by the caller.
- `tpal_rsvp_ind` (RSVP → application interface): `Flow`, `Sender List`, `Outgoing Traffic`, `Sender Object ID` (−1), `RSVP Profile`.
- `rsvp_req` (TPAL → RSVP): `Sender`, `Flow`, `Incoming Traffic`, `Style` (0), `Sender Descriptor`, `RSVP Profile`, plus `Session` as used by the code.

TPAL request codes (remote-interrupt code to `tpal`): OPEN 1, CLOSE 2, ABORT 3, SERV_REG 4, CLOSE_CONFIRM 5 (carried inside a `gna` packet's `command` field, not as an interrupt), REMOTE_DATA_REQUEST 6. TPAL event codes delivered to applications as remote-interrupt codes: REQ/IND/CONF masks 0x1/0x2/0x4 with service bits FIN_RECEIVE 0x8, OPEN 0x10, DATA 0x20, CLOSE 0x40, ABORT 0x80 → IND_OPEN 0x12, IND_DATA 0x22, IND_CLOSE 0x42, IND_ABORT 0x82, IND_FIN_RECEIVE 0x0A, CONF_OPEN 0x14, CONF_CLOSE 0x44; SERV_REGISTER 0x100, NET_QUERY 0x200, REMOTE_DATA 0x400, SERVER_BUSY 0x800, ERROR 0x1000. `[tpal.h]`

---

## 10. Statistics `[mgr.c] [conn.c] [mgr.m] [conn.m] [tpal_tcp.c] [tpal_udp.c] [udp.c]`

Capture modes are the OPNET defaults declared in the models (`bucket/default total/<mode>` or `sample`); "+0.0" means the model writes an extra zero sample right after the value so that `sum_time` (sum divided by elapsed time) yields a rate.

### 10.1 Node-level `TCP` group (local scope)

| statistic | written when | value | mode |
|---|---|---|---|
| `TCP.Load (bytes)` / `(packets)` | application packet accepted by the manager (SEND) | bytes / 1 | sum |
| `TCP.Load (bytes/sec)` / `(packets/sec)` | same | bytes (+0.0) / 1 (+0.0) | sum_time |
| `TCP.Traffic Received (bytes)` / `(packets)` | packet delivered to the application | bytes / 1 | sum |
| `TCP.Traffic Received (bytes/sec)` / `(packets/sec)` | same | (+0.0) | sum_time |
| `TCP.Delay (sec)` | packet delivered | now − stamp at sender's TCP | sample mean |
| `TCP.Segment Delay (sec)` | every acceptable segment (sequence test) and SYN | now − segment stamp | sample mean |
| `TCP.Retransmission Count` | timeout retransmission, fast retransmission, SYN resend, go-back-N/SACK retransmission (one per segment) | 1 | sum |
| `TCP.Connection Aborts` | every application ABORT command (even for unknown connections) | 1 | sum |
| `TCP.Connection Aborts (RST Sent)` | retransmission limit reached | 1 | sum |
| `TCP.Connection Aborts (RST Rcvd)` | RST received in a synchronised state | 1 | sum |
| `TCP.Active Connection Count` | active OPEN accepted (+1), SYN matched to a listener (+1), connection CLOSED/ABORTED (−1, only if it was counted), passive reset (−1) | ±1 | sum, no reset |
| `TCP.Blocked Connection Count` | OPEN refused by the threshold | 1 | sum, no reset |

Global scope (whole network): `TCP.Delay (sec)`, `TCP.Segment Delay (sec)`, `TCP.Retransmission Count` (same write points).

### 10.2 Per-connection `TCP Connection` group (dimension 32, index = `conn_id`, registered only when `conn_id < 32`; annotated with the connection string)

| statistic | written when | mode |
|---|---|---|
| `Load (bytes|packets|bytes/sec|packets/sec)` | SEND (manager) | sum / sum_time |
| `Delay (sec)` | delivery | sample mean |
| `Segment Delay (sec)` | segment accepted | sample mean |
| `Received Segment Sequence Number` | segment accepted (seq after SYN strip) | sample |
| `Received Segment Ack Number` | ACK test | sample |
| `Sent Segment Sequence Number` / `Sent Segment Ack Number` | every segment sent (seq; RCV.NXT) | sample |
| `Congestion Window Size (bytes)` | every cwnd change | sample |
| `Segment Round Trip Time (sec)` / `Segment Round Trip Time Deviation` | RTT update | sample mean |
| `Traffic Received (bytes|packets|bytes/sec|packets/sec)` | delivery | sum / sum_time |
| `Remote Receive Window Size (bytes)` | window update, SYN | sample |
| `Retransmission Timeout (seconds)` | RTO changes (RTT update, timeout backoff, timer arming) | sample |
| `Flight Size (bytes)` | ACK processing, data sent, retransmission (= SND.MAX − SND.UNA) | sample, square-wave |
| `Selectively ACKed Data (bytes)` | SACK/ACK processing, 0 on timeout | max value, square-wave |
| `Send Delay (Nagle's) (sec)` / `(RCV-WND)` / `(CWND)` | when data blocked by that limit is finally sent | max value |
| `Retransmission Count` | as node-level | sum |

### 10.3 TPAL-side session statistics (local)

`tpal_intf_tcp_v3`: `TCP.Number of Sessions over TCP` (written on every indication with the current session-table size), `TCP.Session Send Rate (packets|bytes|packets/sec|bytes/sec)` (application packet handed to TCP; +0.0 for the rates), `TCP.Session Receive Rate (…)` (packet delivered to the application), `TCP.Session Delay (sec)` (now − creation time of the TPAL encapsulating packet, i.e. time from the sender's TPAL to the receiver's TPAL). `tpal_intf_udp_v3`: the same set under `UDP.*` (`UDP.Number of Sessions over UDP`, `UDP.Session Send Rate …`, `UDP.Session Receive Rate …`, `UDP.Session Delay (sec)`). UDP module: `UDP.Traffic Sent (Packets/Sec)`, `UDP.Traffic Sent (Bytes/Sec)` (datagram length incl. 8-byte header), `UDP.Traffic Received (Packets/Sec)`, `UDP.Traffic Received (Bytes/Sec)`, each with +0.0.

---

## 11. Timers, constants and formulas (summary card)

- Slow-timer quantisation: `fire(now, T) = ceil((ceil(now/G)·G + T)/G)·G` if G used, else `now + T`. RTT with G: `ticks·G` with ticks as in §5.5.
- Fast timer (delayed ACK): `t = ceil(now/D)·D`; if `t − now < 1 ms` then `t = now + D`.
- RTO: `srtt += g·(R − srtt)`; `rttvar += h·(|R − srtt_old| − rttvar)`; `rto = clamp(srtt + k·rttvar, min, max)`; seeds `srtt = RTO0/2`, `rttvar = 0`, `rto = RTO0`. Backoff: `rto = min(2·rto, max)` per timeout; reset to the estimator value on the next new ACK.
- Loss (timeout): `ssthresh = max(flight/2, 2·MSS)`, `cwnd = MSS`. Fast retransmit: same ssthresh (rounded down to MSS multiple if `MSS Boundary`), Reno/New Reno `cwnd = ssthresh + n·MSS`, Tahoe `cwnd = MSS`. ECE: `cwnd = max(cwnd/2, MSS)`, ssthresh as above.
- Growth: slow start `cwnd = min(cwnd + MSS, ssthresh)` per ACK; avoidance `cwnd += max(1, MSS²/cwnd)`.
- Initial window: `n·MSS` or `min(4·MSS, max(2·MSS, 4380))`; idle restart after `current_rto` idle: `ssthresh = max(cwnd, ssthresh)`, `cwnd = IW`.
- Default receive buffer `min(4·MSS, 65535)`; window clamp 65535 / 1 073 725 440.
- ISS auto: `fmod(now·250000, 2^32)` truncated to 32 bits.
- On-wire header: 20 bytes + 4 (MSS, SYN only) + 4 (window scale, SYN only) + 4 (SACK-permitted, SYN only) + 12 (timestamps, every segment once negotiated) + 2 + 8·blocks (SACK option) + 6 per CC option; data = application bytes (padded to whole bytes). IPv4 adds 20.
- TIME_WAIT 10 s. Ephemeral ports from 1024 upward. Connection ids from 1 upward per node. Per-connection statistics for ids 1..31.

---

## 12. TPAL `[tpal.c] [tpal_tcp.c] [tpal_udp.c] [tpal_rsvp.c] [tpal_api.c] [tpal.h]`

### 12.1 `tpal_v3`

States: `pre_init` (initial, forced-like but unforced with no label) → `pre_init_0` → `pre_init_1` → `pre_init_2` → `pre_init_3` → `init` → `wait`, each step on a zero-delay self interrupt (`SELF_NOTIF`); `wait` is the only steady state; forced states `reg`, `open`, `req`, `error_trap` each return to `wait`.

| from | to | condition |
|---|---|---|
| wait | reg | ICI format `tpal_serv_reg` and interrupt code SERV_REG (4) |
| wait | open | ICI format `tpal_req` and code OPEN (1) |
| wait | error_trap | unknown ICI format |
| wait | req | any other `tpal_req` interrupt, or ICI format `tpal_rsvp_ind` |
| req | error_trap | `tpal_req` whose `Transport ID` is unset |
| req | wait | default |

- `pre_init_0`: resolve the module's `Address` attribute: "Auto Assigned" → the node's hierarchical name; static names must be unique in the network (a dynamic duplicate is renamed to a running integer; two equal static names end the simulation). Register `protocol = tpal` in the process registry; initialise the global service list.
- `init` exit: for each outgoing stream of the module: follow it to the neighbour; a neighbour with a registered `protocol` is a transport → create a record {name, stream index, module id, net id = grandparent (subnet) objid, pointers to the node-wide session/throughput/load counters} and spawn the interface child named by the protocol table (`tcp`→`tpal_intf_tcp_v3`, `udp`→`tpal_intf_udp_v3`, `aal`→`tpal_intf_aal5_v2`, `x25`, `fr`, `ncp`, `ddp`, `fc_trans`), invoking it with the TPAL address; the first TCP or UDP transport also creates the single `tpal_intf_rsvp` child and the module shared memory {TCP session table, UDP session list, RSVP status, local address}; after the scan the RSVP child is invoked once and a `ddp` (direct delivery) transport record on stream index 10 is created. Other neighbours are applications {objid, stream index}. Finally `node_connected` is computed (any radio/bus transmitter, or a point-to-point transmitter with a link).
- `reg`: build a service record {host = own TPAL address, service name, port, popularity, server type, node objid, IP mode (v4/v6/dual), protocol ("aal5"/"aal2" normalised to "aal"), net id from the transport record}; drop with a log if the protocol has no transport on this node; add to the global list unless an identical record exists.
- `open`: read `Protocol`, `Remote Address`, `Service`, `Remote Port`, `flags`; empty remote address → "Random TPAL Host" (log). Unsupported protocol → log. If the remote address is one of the Random classes: an unconnected node selects itself, otherwise `server select`: candidates are service records with a compatible IP mode, matching service name (or, when no name, matching port) and protocol, excluding the local stand-alone host, filtered by class (any / same subnet / different subnet); one is drawn with probability proportional to popularity (`uniform(0, Σpop)` walk); none → log "random host not found". A multicast group name passes straight through. For a unicast active open with a service name the registry is searched for host+protocol+service (and port if the record has one) to fill `Remote Port`; failing that for host+protocol+port; nothing found → log and do not invoke the transport. If a port is known (or a passive open), locate the application record for the interrupt source and invoke the transport child with it (unknown source → warning).
- `req`: `tpal_rsvp_ind` → invoke the RSVP child; otherwise invoke the transport child named by `Transport ID`.
- `error_trap`: invoke the transport by `Transport ID`, else by the interrupt source module, else by the `Protocol` field; log if none.

### 12.2 `tpal_intf_tcp_v3`

States: `init` (initial, two steps around a zero-delay self interrupt), `wait` (steady), forced `open`, `data_snd`, `data_rcv`, `ind`, `req`, each back to `wait`.

Init: create the session hash table keyed by `conn_id`; publish it in the module shared memory; register with the TCP API (discovers the `tcp` module, stream index, shared next-port pointer, dispatch handle); register the TPAL address → IP address map entry for this node (`ip_addr_found` false if the node has no IP address); register `tpal_map` in the process registry; `cur_assigned_port = 1024`; bind the stream from the TCP module to this child (so stream interrupts on it invoke the child directly); register the `TCP.Session …` statistics.

Event classification in `wait`:

| source | condition | event |
|---|---|---|
| direct stream interrupt from TCP (data) | ICI `tcp_status_ind.conn_id` maps to a session | DATA_IND (unknown connection → ignored) |
| indirect (invoked by `tpal_v3`) stream interrupt | application packet; ICI `tpal_req` gives `Session ID`, `flags` | DATA_REQ |
| remote interrupt from the TCP module, `ICI type` 2 | status ESTAB → CONF_OPEN; FIN_RECEIVED → IND_FIN_RECEIVE; CLOSED → IND_CLOSE; ABORTED → IND_ABORT (ICI destroyed) | |
| remote interrupt from TCP, `ICI type` 1 (`tcp_open_ind*`) | session looked up by `conn id`; state ← BOUND; remote address/port copied into the session and into its `tcp_command_v3` ICI | IND_OPEN |
| remote interrupt from an application | code OPEN → REQ_OPEN; SERV_REG → SERV_REGISTER; CLOSE → REQ_CLOSE; ABORT → REQ_ABORT (NULL session → UNKNOWN) | |

Transitions from `wait` (in order): DATA_REQ → `data_snd`; OPEN_REQ → `open`; DATA_IND → `data_rcv`; INDICATION (any IND except DATA, or CONF_OPEN, or code 8) → `ind`; REQUEST (any REQ except DATA/OPEN) → `req`; default → `wait`.

- `open`: read `Remote Address`, `Remote Port`, `Local Port`, `flags`, `Service`, `Type of Service` from `tpal_req`. Without a local IP address, or if the remote TPAL name has no IP mapping (multicast destinations are rejected for TCP with a log) → `Session ID = NULL`. Else: unspecified local port → the TCP next-available-port (0 = none left → fatal). Create the session {state UNCONF, no RSVP, request ICI, application stream/objid, local port, a copy of the TCP API handle, `receive_request_pending = false`}; command = OPEN_ACTIVE if ACTIVE (ACTIVE|PASSIVE → active with a one-time log), OPEN_PASSIVE if PASSIVE, else fatal; call the TCP API open with options {local port, ToS, inet_support = true}. `conn_id` 0 or −1 → `Session ID = NULL`, log, free. Else session count +1; fill `Transport ID`, `Session ID`, `Remote Address` (canonical TPAL name), `Local Port` in the request ICI; create the session's `tpal_ind` ICI {Session ID, Application ID, Sess Type, Application Type}; insert in the table.
- `data_rcv`: install the session's `tpal_ind`; `flags = EXPEDITED_DATA` if `urgent`; read `packet count`; destroy the TCP ICI; for each packet on the TCP stream: `receive_request_pending = false`; decapsulate the application packet from the TPAL wrapper (field 0); write `TCP.Session Receive Rate` statistics and `TCP.Session Delay` = now − wrapper creation time; send the inner packet on the application stream. Then, if no RECEIVE is pending, issue RECEIVE(1) to TCP and mark pending.
- `ind`: CONF_OPEN: destroy the TCP ICI; issue RECEIVE(1) if none pending (remote interrupt code 4 to the TCP module with the session's command ICI installed, `num_pks = 1`); state ← ESTAB; for an active session on a node with RSVP enabled and an IPv4 address, if the request carries RSVP parameters with an outgoing Tspec, invoke the RSVP child (session type TCP) and mark `rsvp_started`; refresh remote address/port from the command ICI; then fall through to IND_OPEN handling. IND_OPEN: issue RECEIVE(1) if none pending; map the remote IP address back to a TPAL name (log if unknown) and set `Remote Address`/`Remote Port` in both the indication and request ICIs; schedule a remote interrupt at the application with the event code and the `tpal_ind` installed. IND_CLOSE / IND_ABORT: destroy the TCP ICI; if RSVP was started invoke the RSVP child to release the path; notify the application; session count −1; destroy the session (and its TCP ICI). IND_FIN_RECEIVE: notify the application; state ← CLOSE_RCV. Always write `TCP.Number of Sessions over TCP`.
- `data_snd`: `urgent` from EXPEDITED_DATA into the command ICI; take the packet; state CLOSING → log once, destroy the packet; UNCONF → log once but still send; otherwise write `TCP.Session Send Rate` statistics, look for a `gna` packet carrying `command = CLOSE_CONFIRM` (unsegmented packets only), wrap the application packet into a new zero-size packet (field 0 = packet) so that TPAL owns a creation timestamp, hand it to TCP via the API (forced stream send with the command ICI installed); after a CLOSE_CONFIRM also issue CLOSE to TCP and set state CLOSING.
- `req`: install the command ICI; REQ_CLOSE → TCP CLOSE, state CLOSING; REQ_ABORT → TCP ABORT, state CLOSING.

Session states: UNCONF 0, BOUND 1, ESTAB 2, CLOSING 3, CLOSE_RCV 4. The RECEIVE credit protocol means TCP delivers at most one application packet per delivery event per session, and TPAL immediately re-arms; TCP's own batching (`packet count`) delivers everything already complete when the credit arrives.

### 12.3 `tpal_intf_udp_v3`

Same state skeleton (`init`, `wait`, `open`, `data_rcv`, `ind`, `data_snd`, `req`). UDP has no indications from the transport; sessions are a list with flags OPEN (1), ACTIVE (2), BOUND (4).

- Init: session list; publish in shared memory; create a `udp_command_inet` ICI for remote notifications; register the TPAL→IP map and set its receiving stream index; `multicast_mode_enabled` if any IP interface is multicast capable; `cur_assigned_port = 1024`; bind the UDP stream; register `UDP.Session …` statistics.
- `wait` classification: direct stream interrupt = datagram from UDP (DATA_IND): decapsulate the wrapper; read `rem_addr`, `rem_port`, `local_port`, `interface received` from the UDP ICI; find the session: an open session with equal local and remote port and equal remote TPAL name (or equal remote IP when the name cannot be mapped, e.g. after NAT), or a multicast session on the same ports, else the first open *passive* session (remote port −1) on that local port (`passive_session = 1`), which then adopts the sender as its remote peer ("NAT Address" if unmapped) and gets the remote port written into its UDP ICI and both application ICIs; a stray CLOSE `gna` packet (≤ 8 bits) to an unused passive session is discarded; no session → packet destroyed (or stream flushed) and a nonspecific indication (event = IND mask) goes to `ind`. Indirect stream interrupt = DATA_REQ with `Session ID`; remote interrupts from applications: OPEN → REQ_OPEN, CLOSE/ABORT → REQ_CLOSE/REQ_ABORT.
- `open` (and the shared open routine): multicast group names (if multicast enabled) and the two broadcast names are accepted without a map lookup (broadcast → 255.255.255.255); a unicast name must map to an IP address (else `Session ID = NULL`, log). Unspecified local port → scan ephemeral ports from `cur_assigned_port` upward (wrapping to 1024) for one not used by an open session, reusing the record of a closed active session on that port; specified port → reuse a closed passive session record on it. New record: flags 0; session count +1; flags |= OPEN, ACTIVE if requested; a passive session is marked BOUND if a passive session already exists on the port (UDP never closes passive ports — binding is TPAL's job) or if it is the copy created on first data; store remote name/port/ToS/application info; create the `udp_command_inet` ICI with `rem_addr` bound to the session's remote IP field, set `rem_port`, `local_port`, `Type of Service`; if not BOUND issue CREATE_PORT to UDP (forced remote interrupt code 1) and read back `status`: ≠ SUCCESS → log, `Session ID = NULL`, record removed; else BOUND. Then fill the request ICI (`Transport ID`, `Session ID`, canonical `Remote Address`, `Local Port`), create/update the `tpal_ind` ICI, and send CONF_OPEN to the application immediately (UDP needs no handshake); write `UDP.Number of Sessions over UDP`.
- `data_rcv`: if this datagram claimed a passive session: mark it OPEN, adopt the client's ToS if the server's is −1, send IND_OPEN to the application; set `interface received` (IPv4 only) in the indication ICI; write receive statistics and `UDP.Session Delay`; send the inner packet to the application.
- `data_snd`: session must be open; if no destination yet, take `Remote Address`/`Remote Port` from the request ICI (still unknown → fatal); write them and the ToS back into the request ICI; multicast → send to the group; broadcast names → one copy per active, non-loopback, addressed IP interface to that interface's directed broadcast (MPLS broadcast also stamps an LDP identifier); unicast → send. The send routine updates the session's remote IP if changed, sets `rem_port`/`local_port`/`Type of Service` in the UDP ICI, writes send statistics, wraps the packet (zero-size wrapper, field 0), forced-sends it on the UDP stream; for an active session on an RSVP-enabled IPv4 node the first data packet triggers the RSVP child (if the request has an outgoing Tspec); a `gna` CLOSE_CONFIRM in the packet closes the session locally (flag OPEN cleared, RSVP release, IND_CLOSE to the application, counts −1).
- `req`: CLOSE/ABORT on an open session: clear OPEN, RSVP release if started, IND_CLOSE to the application, counts −1, statistic. UDP itself is never told (ports stay bound).

### 12.4 `tpal_intf_rsvp`

States: `create` (initial, forced): read the RSVP module of the node (none or several → RSVP status disabled in shared memory); `wait` (steady); forced `Path`, `Resv`, `Error`.

| from | to | condition |
|---|---|---|
| wait | Path | invoked by the TCP/UDP interface child with argument memory {session type, session pointer, local IPv4} |
| wait | Error | invoked by `tpal_v3` with an RSVP upcall whose code is `RsvpC_Appl_Resv_Error` (4) |
| wait | Resv | upcall code `RsvpC_Appl_Path_Event` (1) |

- `Path`: a session opening (TCP state ESTAB; UDP flag OPEN) → Sender downcall to RSVP (`rsvp_req` with `Session` {dest address, dest port, protocol id}, `Sender` {local address, source port}, `Flow` = outgoing Tspec, `Incoming Traffic` = the Tspec the receiver should use); closing → Path Release downcall. Downcalls are remote interrupts to the RSVP module with the ICI installed.
- `Resv`: on a Path upcall: if the upcall carries an "Outgoing Traffic" Tspec with non-zero bucket rate, this receiver issues its own Sender downcall back towards the sender; find the matching local TCP/UDP session (destination address/port and source port), mark it RSVP-started/resolved, decide a reservation from the session's `RSVP Parameters` profile list (first profile whose threshold ≤ requested bandwidth and whose sender list includes the sender; flowspec bandwidth/buffer may be taken from the Path message or from the profile) and issue a Reserve downcall {Session, Style, Sender Descriptor, RSVP Profile}, possibly deferred.
- `Error`: on a Resv Error upcall: decide a retry from the profile (returns new parameters, style and a defer time) → Reserve downcall after the defer time; else Resv Release downcall.

### 12.5 UDP module (`rip_udp_v3`) `[udp.c]`

States: `init` (initial, two steps), `idle` (steady), forced `CREATE`, `SEND`, `ARRIVE`. Transitions: idle → CREATE on remote code 1 (CREATE_PORT), idle → SEND on a stream interrupt from an application stream, idle → ARRIVE on a stream interrupt from `ip_encap`; each forced state returns to `idle`.

- CREATE: `local_port` already in the port table → `status = EADDRINUSE` (log); unspecified port → first free port counting up from 256 (`port_id_new` starts at 255 and is pre-incremented); unspecified stream → derive from the stream to the requester; record {app objid, stream, port, inet flag}; `status = SUCCESS`. LAN-object bookkeeping aside, ports are never released.
- SEND: payload > (65535 − 8)·8 bits → drop with a log; else build `udp_dgram_v2` {src port, src minor port, dest port, length = 8 + payload bytes}, write `UDP.Traffic Sent` statistics (bytes = length), fill `inet_encap_req` {dest_addr, src_addr, connection_class, Type of Service, src_mac_addr, vrf_index; multicast major/minor ports for RIP/RIPng/HSRP/… multicast on ports 520/521/1985/698; out_intf_index for DHCPv6 port 546} and forced-send to IP.
- ARRIVE: statistics; look the destination port up; unknown → drop with a log; else forward the payload to the owning application's stream with `udp_command_inet` (or `_v3`) installed {rem_addr, rem_port, local_port, interface received, incoming_intf_index, Type of Service}.

---

## 13. Known OPNET simplifications and deviations from the RFCs

1. **No checksum, no header-length nibble; `data_len` is the sequence-space length.** `[pk] [conn.c]`
2. **Header size = 20 bytes + the options actually set** (§8.1, `[doc.pk]`). Option sizes are the padded on-wire sizes (window scale 4 instead of 3, SACK-permitted 4 instead of 2, timestamps 12 instead of 10); there is no header-length field, so the receiver never parses a header, it reads fields.
3. **TIME_WAIT = 10 s**, not 2·MSL = 240 s. Any event in TIME_WAIT other than the timeout restarts the 10 s timer (the exit executive cancels it, the enter executive of the self-loop re-arms it), which is the RFC 793 behaviour for a retransmitted FIN; only the duration deviates. `[conn.c]` `(fact-check; an earlier draft wrongly claimed the timer was cancelled without re-arming)`
4. **In-window SYN in a synchronised state aborts without sending a RST** (RFC 793 says RST; RFC 5961 says challenge ACK). `[conn.c]`
5. **ACK of unsent data** is answered with an ACK and otherwise ignored (RFC 793 behaviour) — matches. **Old duplicate ACK with data** is accepted for its data. `[conn.c]`
6. **Slow start increments by one MSS per ACK and is clamped to ssthresh**; no ABC (RFC 3465). Congestion avoidance adds `MSS²/cwnd` (at least 1 byte). `[conn.c]`
7. **Fast retransmit threshold is an attribute** (default 3). Reno's exit from recovery is detected by `dup_ack_cnt ≥ threshold` on the next new ACK and sets `cwnd = ssthresh` (no partial-ACK handling, classic Reno). New Reno deflates by acked bytes + MSS per partial ACK and retransmits exactly one segment per partial ACK; recovery ends when SND.UNA ≥ `snd_recover` with `cwnd = min(ssthresh, flight + MSS)` (RFC 2582 "set cwnd to min(ssthresh, FlightSize + SMSS)" option). `[conn.c]`
8. **SACK recovery** follows Fall & Floyd's pipe algorithm (not RFC 3517 exactly): pipe decremented by `2·acked` for ACKs inside the retransmitted range, scoreboard cleared on timeout or reneging, at most one MSS retransmitted per hole per event, up to 4 blocks per segment (3 with timestamps). `[conn.c]`
9. **Timestamps**: RTT measured on every ACK (no Karn skip); PAWS check is a simplified "timestamp ≥ last and seq ≤ last ACK sent on data" test; the SYN's timestamp value is the connection start time cast to an integer rather than the clock. `[conn.c]`
10. **Karn**: RTO is not updated for ACKs of retransmitted data, but the smoothed estimators *are* updated with that sample (RFC 6298 says do not sample at all). `[conn.c]`
11. **Persist timer** has no exponential backoff (constant `Persistence Timeout`), and the window probe sends one byte of *new* data that is also queued for retransmission. `[conn.c]`
12. **Receiver**: data is delivered as soon as a complete application packet is reassembled, independent of PSH; the application must grant RECEIVE credits (TPAL grants one at a time, so each delivery event delivers all completed packets). Receive window advertisement depends on the threshold attribute; with the default 0 the window is constant (buffer never fills). `[conn.c]`
13. **Delayed ACKs** are on a global time grid (fast timer), not per-connection; `Maximum ACK Delay` ≥ delay > 0 uniformly. Once CLOSE has been requested `max_ack_delay` becomes 0 for that connection (immediate ACKs). `[conn.c]`
14. **Retransmission limits** (attempts or interval) replace the R1/R2 thresholds of RFC 1122; reaching the limit sends a RST (seq = SND.MAX) and aborts. SYN resends caused by simultaneous open / FIN-in-SYN_RCVD do not count as attempts. `[conn.c]`
15. **Connection acceptance** can be refused by `Active Connection Threshold` (RST+ACK to the SYN) and by the application's `accept status`. `[mgr.c] [conn.c]`
16. **Port model**: ephemeral ports start at 1024 and only increase until INT_MAX−1, then a linear search; ports held by closed connections are never checked before wrap-around (so a re-used port below the counter is accepted only if the TCB is gone). Connection ids are never reused. `[mgr.c]`
17. **Node failure** freezes all TCP timers (they fire as no-ops) rather than resetting connections. `[conn.c]`
18. **Segment size vs. MSS**: the MSS option carries the configured MSS of the sender (not MTU-derived unless Auto-Assigned); the negotiated `snd_mss = min(own, peer)` is also bounded by the explicit receive buffer. `[conn.c]`
19. **ISS** is derived from simulation time (250 kHz clock), never random; `Initial Sequence Number` is cosmetic.
20. **UDP never releases ports**; TPAL/UDP has no CLOSE on the wire except the application-level `gna` CLOSE packets. `[udp.c] [tpal_udp.c]`
21. **TPAL delay statistics** measure from TPAL to TPAL (wrapper creation), TCP's `Delay (sec)` from TCP ingress to TCP egress (application packet stamp), `Segment Delay` from segment creation to arrival; none includes application queueing.
22. **A zero-length segment offered one past an unacknowledged FIN is sent as that FIN again, not as a pure ACK.** `[conn.c]` (MEASURED and read from the model, 2026-12-10, through the `tcp-transfer` comparison.) The sequence-space accounting is the RFCs': a FIN occupies one sequence number and SND.NXT after it is SND.FIN_SEQ + 1 (the send procedure lengthens the segment by one for the FIN and returns `seq + seg_len` as the new SND.NXT). The deviation is in the segment: the same procedure - the one place every segment leaves a connection through - puts the FIN flag back on any segment of zero sequence length offered at SND.FIN_SEQ + 1 while the FIN is unacknowledged, decrements its sequence number to SND.FIN_SEQ and gives it length one. RFC 793 §3.9 and RFC 9293 §3.10.7.4 prescribe `<SEQ=SND.NXT><ACK=RCV.NXT><CTL=ACK>` there, i.e. a pure ACK one past the FIN; the reference's segment is also legal (an unacknowledged FIN may be retransmitted at any time, and both carry the same ACK number, so the close completes identically) but carries a sequence number one lower. The companion rule in the same procedure puts the FIN on any segment that REACHES SND.FIN_SEQ (zero length offered there, or the last data segment when `Send FIN with Data` is enabled), so the FIN is attached at the output point rather than only by the close path. Reached whenever a close crosses - a simultaneous close, or a FIN that sits behind a long transmit queue - and visible in `TCP Connection.Sent Segment Sequence Number`. Our implementation follows the reference; sim/docs/tcp.md issue 16 has the measurement and the test.

---

## 14. Acceptance tests (our C++ implementation must pass)

Analytic tests assume the node parameters stated; "OPNET" tests compare against a VM run (`~/bin/winrun`) with the same scenario, 20–30 seeds, aggregate statistics.

T-01 **Segment on-wire size** (analytic, §8.1): with all options Disabled, a 1000-byte application packet produces one 1020-byte segment and the pure ACK answering it is 20 bytes; the SYN is 24 bytes (MSS option) and the SYN-ACK 24 bytes. With `Window Scaling`, `Selective ACK (SACK)` and `Timestamp` all Enabled on both sides: SYN and SYN-ACK are 44 bytes, every later segment carries 12 extra bytes, and an ACK holding two SACK blocks is 20 + 12 + 2 + 16 = 50 bytes. The IP datagram adds 20 bytes. Check via the link-layer byte counters and `IP.Traffic Sent (bytes/sec)`.

T-02 **Three-way handshake timing**: client active open at t0 over a link with one-way delay d; the client's `ESTAB` indication is at t0 + 2d (the SYN-ACK arrives) and the server's at t0 + 3d (the client's ACK arrives) `(port: the earlier text claimed t0 + 2d for the server, which is before its ACK can arrive)`. The client's ACK of the SYN-ACK is scheduled on the delayed-ACK timer *at the current time*, i.e. it adds no delay, and the server's open indication to its application is at t0 + d. Exactly 3 segments; the SYN carries `MSS Option`; `Active Connection Count` is 1 on both nodes.

T-03 **ISS auto**: with `Initial Sequence Number = Auto Compute`, a connection opened at t = 1.0 s has ISS = 250000; at t = 0 ISS = 0. SND.NXT after the SYN = ISS + 1.

T-04 **Delayed-ACK grid**: `Clock Based`, D = 0.2: a lone data segment received at t = 0.73 is ACKed at t = 0.8; received at 0.8000005 → ACK at 1.0; `Segment/Clock Based`, `Maximum ACK Segments` = 2: two back-to-back segments produce one immediate ACK on the second.

T-05 **Nagle**: `Nagle = Enabled`, MSS 1460, application sends 100-byte packets every 1 ms, RTT 100 ms: only the first small segment goes out immediately; the rest coalesce into ≤ MSS segments once per RTT; with `Nagle = Disabled` every packet becomes its own segment (window permitting). `Send Delay (Nagle's)` > 0 only in the first case.

T-06 **Sender SWS**: SND.WND = 2000, MSS 1460, 3000 bytes queued: first segment 1460, then nothing until an ACK (540 < MSS and more data waits), second 1460 then 80.

T-07 **Receiver window, threshold 0**: the advertised window is constant = Receive Buffer (8760 by default) regardless of RECEIVE credits.

T-08 **Receiver window, threshold 0.5**, buffer 8760, MSS 1460: with 2000 bytes held, `limit = 4380`, `free = 8760 − (2000 mod 4380) = 6760` → advertised 6760; with 4500 held → `8760 − 120 = 8640`; when the buffer is full and holds no complete packet → MSS.

T-09 **Slow start / congestion avoidance trajectory**: Reno, IW 2·MSS, no loss, infinite receive window, delayed ACKs disabled on the receiver (`Maximum ACK Delay 0`): cwnd after each round trip = 2, 4, 8, … MSS (one MSS per ACK) until it reaches ssthresh = 65535 → then +MSS per RTT (integer `MSS²/cwnd`, +1 byte floor). Check the `Congestion Window Size (bytes)` vector exactly.

T-10 **Timeout behaviour**: drop the 5th data segment of a bulk transfer (deterministic drop hook), Basic flavour (no fast retransmit): the retransmission happens at `fire(send_time, current_rto)` with the slow-timer quantisation (G = 0.5: next multiple of 0.5 after `ceil(send/0.5)·0.5 + RTO`); after it `cwnd = MSS`, `ssthresh = max(flight/2, 2·MSS)`, `current_rto` doubled (≤ max), `Retransmission Count` = 1, SND.NXT = retransmitted seq + MSS, then go-back-N resumes.

T-11 **RTO estimator**: constant RTT R, G = Not Used, Initial RTO 3, gains 1/8, 1/4, k = 4: after the first measurement `srtt = 1.5 + (R − 1.5)/8`, `rttvar = |R − 1.5|/4`, `rto = clamp(srtt + 4·rttvar, 1, 64)`; verify the `Retransmission Timeout (seconds)` and `Segment Round Trip Time (sec)` samples for the first three ACKs.

T-12 **Timer-granularity RTT**: G = 0.5, send at 0.70, ACK at 1.65 → ticks = floor(1.65/0.5)=3 − ceil(0.70/0.5)=2 + 1 = 2 → RTT sample 1.0 (not 0.95); send at 0.6, ACK at 0.9 → 0 ticks → RTT 0.

T-13 **Karn**: a retransmitted segment's ACK updates `srtt/rttvar` but not `current_rto` when Karn is Enabled and timestamps are off; with Karn Disabled the RTO is updated.

T-14 **Fast retransmit (Tahoe)**: `Fast Retransmit Enabled, Fast Recovery Disabled`, threshold 3, one lost segment in a window of 8: the third duplicate ACK triggers one retransmission (`Retransmission Count` +1), `ssthresh = max(flight/2, 2 MSS)`, `cwnd = MSS`, SND.NXT reset to the lost segment (go-back-N follows), no RTO timeout occurs.

T-15 **Fast retransmit + recovery (Reno)**: same scenario, `Fast Recovery Reno`: after the retransmission `cwnd = ssthresh + 3·MSS`; each further duplicate adds MSS; SND.NXT is restored so new data can be sent while `cwnd` allows; on the first new ACK `cwnd = ssthresh`.

T-16 **New Reno**: two losses in one window: exactly one fast retransmit per window; each partial ACK retransmits the next unacknowledged segment, `cwnd = cwnd − acked + MSS`; at full ACK `cwnd = min(ssthresh, flight + MSS)`.

T-17 **SACK**: `Selective ACK Enabled` both sides: SYN and SYN-ACK carry `SACK-Permitted Option`; a receiver holding out-of-order data attaches a SACK option (first block = most recent segment), segment size grows by 8 bytes per block, ≤ 4 blocks; with two losses the sender retransmits only the two holes (no go-back-N), `Selectively ACKed Data (bytes)` equals the sum of SACKed bytes, 0 after a timeout.

T-18 **Window scaling** (the requested shift is computed once, when the SYN/SYN-ACK is built, and is what the connection later encodes `RCV.WND` with — recomputing it from `rcv_buff` after the Windows/Solaris receive-buffer adjustment can give a different shift than the one advertised `(port)`): Receive Buffer 1 000 000, `Window Scaling Enabled` on both: requested shift is the smallest s with 65535 << s ≥ 1 000 000 (s = 4); the window field carries `RCV.WND >> 4`; with scaling Disabled the buffer is truncated to 65535 (log). With one side Passive and the other Enabled the option is negotiated; with Passive on the active side it is disabled.

T-19 **Timestamps**: both Enabled, Clock Tick 500 ms: every segment with ACK carries a timestamp = floor((now − start)/0.5) and echoes the peer's; the measurement starts at `echo·0.5 + conn_start` and the sample is `ticks(start, arrival) · G` with `G` the Timer Granularity, like every other sample `(corrected)`. With `Timer Granularity = Not Used` the sample is the raw `(arrival − conn_start) − floor((send − conn_start)/0.5)·0.5`, i.e. the true round trip plus the rounded-away part of the send time. Data-space MSS − 12.

T-20 **ECN**: both Enabled: SYN carries ECE+CWR, SYN-ACK carries ECE; data requests ECT, pure ACKs do not; a CE-marked arrival makes the receiver set ECE on all ACKs until a CWR data segment arrives; the sender halves `cwnd` once per window and sets CWR on the next data segment.

T-21 **Persist timer**: receiver advertises window 0 after some data (threshold 1.0 scenario, no RECEIVE credits): once all data is ACKed the sender probes with a 1-byte segment every `fire(now, Persistence Timeout)`; the probe is retransmitted by the RTO machinery; when the window opens the probe's byte is ACKed and transfer continues.

T-22 **Retransmission limits (attempts)**: `Maximum Data Attempts 6`, peer unreachable: data is retransmitted 6 times with RTO doubling (3, 6, 12, 24, 48, 64, 64 with max 64, quantised to G), then a RST (seq = SND.MAX) is sent, the application gets `ABORTED`, `TCP.Connection Aborts (RST Sent)` = 1, `Active Connection Count` back to 0. **(interval mode)** `Time Based`, data interval 480: the RST is sent exactly at first-transmission time + 480 s (the first transmission time is reconstructed as `first timeout − RTO`).

T-23 **Connect attempts**: SYN to a dead host with `Maximum Connect Attempts 3`: 3 SYN retransmissions then RST + ABORTED; `Connection Aborts (RST Sent)` = 1.

T-24 **RST handling**: a segment to a port without a listener gets RST+ACK with seq 0 and ack = SEG.SEQ + SEG.LEN (SYN: +1); an ACK to an unknown connection gets a RST with seq = SEG.ACK and no ACK; an RST to an unknown connection is dropped; an RST in ESTAB aborts without reply and increments `Connection Aborts (RST Rcvd)`.

T-25 **Passive reset**: a listener that received a SYN and then a RST returns to LISTEN, decrements `Active Connection Count`, notifies the application `ABORTED`; a subsequent passive OPEN from the application re-binds the same TCB with a new `conn_id` without creating a new process.

T-26 **Active Connection Threshold = 1**: the second active OPEN on a node returns `conn_id = −1`, `Blocked Connection Count` = 1; a second incoming SYN while one connection is active is answered with RST+ACK.

T-27 **Graceful close sequence**: client CLOSE after data: FIN (separate segment unless `Send FIN with Data`), FINWAIT1 → FINWAIT2 on its ACK, → TIME_WAIT on the peer FIN (ACKed), → CLOSED exactly 10 s after the last event processed in TIME_WAIT (10 s after entry when nothing else arrives); the server goes CLOSE_WAIT (`FIN_RECEIVED` to the application once its buffer is drained), LAST_ACK on its CLOSE, CLOSED on the final ACK; both applications get `CLOSED`; `Active Connection Count` returns to 0 on both nodes; simultaneous close yields CLOSING → TIME_WAIT.

T-28 **FIN in SYN_RCVD** (server CLOSE before the handshake completes): SYN-ACK is resent together with the FIN marking (RSND_SYN_FIN), ssthresh/cwnd reduced but no attempt counted; the connection ends in FINWAIT1 → … normally.

T-29 **Statistics write points**: for a 10-packet transfer verify counts and values of `TCP.Load (packets)` (10 at the sender), `TCP.Traffic Received (packets)` (10 at the receiver), `Delay (sec)` samples = 10 with values = receive time − time TCP received the packet from TPAL, `Segment Delay` samples = number of segments received, `Flight Size` ≤ min(cwnd, SND.WND) always, `Sent/Received Segment Sequence Number` vectors monotone except retransmissions, and the `(…/sec)` statistics reproduce the +0.0 sample pattern (two samples per event).

T-30 **Per-connection statistic dimension**: connection ids ≥ 32 produce no `TCP Connection.*` samples; ids 1..31 do, annotated `Conn <id> [<app>]: (Port <l>) <-> <node> (Port <r>)`.

T-31 **MSS auto-assignment**: `Maximum Segment Size = Auto-Assigned` on an Ethernet node → MSS option 1460 (MTU 1500 − 40), `Receive Buffer Default` → 5840; on a node whose first interface MTU is 4470 → MSS 4430.

T-32 **Receive Buffer Adjustment**: buffer 8760, negotiated MSS 1460: None → 8760; Solaris Based → 8760 (already a multiple); Windows Based → 8760 (6·1460, even); buffer 8192 → Solaris 8760, Windows 8760; buffer 10000 → Solaris 10220 (7·1460), Windows 11680 (8·1460).

T-33 **Idle restart**: after an idle period longer than `current_rto` with nothing in flight, the next send starts from `cwnd = IW` and `ssthresh = max(old cwnd, ssthresh)`.

T-34 **Port allocation**: three active opens from one node use local ports 1024, 1025, 1026 (TPAL reads the next-available-port before each open); the manager's counter advances to `max(local_port + 1)`; an application-chosen port 1500 while the counter is at 1027 moves the counter to 1501.

T-35 **TPAL session plumbing**: a client application OPEN (active, service "http", random remote host) selects a server from the registry with probability ∝ popularity (chi-square over 1000 draws vs. the configured popularities), fills `Remote Port` from the registration, the `tpal_req` gets `Session ID`/`Transport ID`; the client application receives `CONF_OPEN` (0x14) when TCP reports ESTAB, the server application receives `IND_OPEN` (0x12) when the SYN arrives (via `tcp_open_ind`), data arrives as `IND_DATA` (0x22) stream interrupts with `flags = EXPEDITED_DATA` for urgent data, CLOSE flows end in `IND_CLOSE` (0x42) on both sides, `TCP.Number of Sessions over TCP` tracks the live sessions, `TCP.Session Delay` = TPAL-to-TPAL latency.

T-36 **TPAL/UDP**: passive UDP session on port P; a datagram from an unknown client binds the session to that client (IND_OPEN at the server, remote address/port set), subsequent datagrams go to the same session; a datagram to an unbound port is dropped with a log (`UDP.Traffic Received` still counts it); UDP datagram length field = 8 + payload bytes; payloads > 65527 bytes are dropped.

T-37 **Determinism**: all of the above produce bit-identical statistics for 1, 2, 4, 8 threads and the same seed (TCP uses no randomness except the TPAL server draw, which must use the node's RNG stream).

T-38 **OPNET comparison** (multi-seed, aggregate): (a) single bulk FTP transfer client→server over a 1 Mbit/s, 50 ms link with the `Default` preset — compare download time, retransmission count, cwnd trajectory shape; (b) same with a 1 % random loss (deterministic drop list extracted from OPNET's trace) — compare retransmission count and throughput within 5 %; (c) HTTP with Nagle Enabled — page response time within 5 %; (d) `SACK` preset vs. `Reno` preset under 2 % loss — ordering of throughputs must agree.

T-39 **TIME_WAIT restart** (analytic, §5.6; added by the fact-check): client enters TIME_WAIT at t1; drop the client's final ACK so the server retransmits its FIN, arriving at t1 + 3 s: the client answers with a pure ACK (`ack = RCV.NXT`), stays in TIME_WAIT, and the `tcp_conn_v3` process is destroyed at t1 + 13 s, not t1 + 10 s; a second retransmitted FIN at t1 + 9 s moves the destruction to t1 + 19 s. The `tcp_status_ind` with `CLOSED` reaches the application once, on entry to TIME_WAIT, and `Active Connection Count` drops to 0 only when the process is destroyed. The server, in LAST_ACK, goes CLOSED on the first ACK that covers its FIN.

T-40 **Preset decoding** (analytic, §7.2; added by the fact-check): a node with `TCP Parameters = Solaris 2.6` ACKs a lone data segment received at t = 0.73 s at t = 0.8 s (grid 0.1 s), one with `Solaris 2.7` at t = 0.75 s (grid 0.05 s), and one with `Windows XP` at t = 0.8 s (base default 0.2 s); the loader must therefore accept a raw double that is absent from the `Maximum ACK Delay` symbol map. A node with `Solaris 2.9` advertises 49152 in the SYN and uses `Maximum Connect Interval 480` (SYN retransmissions stop with a RST at first-SYN time + 480 s); `HP-UX 10.x/11.x` exposes `Version/Flavor = "HP-UX 10.x.11.x"` (with the dot) in its attribute dump. Every preset row count in the §7.2 table equals the number of overrides the loader reports.

---

## 15. Open points

Resolved in the verification pass (kept for traceability): packet-size semantics of unset fields (§8.1, from `[doc.pk]`: only set fields count); the integer overrides inside the Windows/Solaris/NT presets (§7.2, decoded from the binary); the `Maximum Connect Interval` base default (180 s; stored as the symbol `180`, whose map entry is the double 180.0 `(fact-check)`); the content of the `Time Based` preset row (it only switches the mode and blanks the attempt counts — intervals stay 180/480).

Still open:

1. `tcp_traffic_analyzer` (a separate node/process model in the `tcp` directory) is out of scope here.
2. Behaviour of `op_pk_send` vs `op_pk_send_forced` ordering between TCP's data stream and the installed ICI is kernel-level (see `sim/docs/kernel.md`); the TCP model relies on forced sends whenever an ICI is reused.
3. The `Full-Featured` preset stores the label `As Specified` for `Receive Buffer Adjustment`. The integer stored beside a symbolic preset value is always 0 (it is 0 beside `Solaris Based` too), so it does **not** tell us what OPNET resolves this label to `(fact-check)`. Candidates: OPNET's attribute loader rejects the unknown symbol and keeps the base default `None` (the most likely reading of "as specified", i.e. "use the buffer size as configured"), or it logs a warning and leaves the integer 0 (= `None`); both give `None`, but this must be confirmed by a VM run of the `Full-Featured` preset with `Receive Buffer 10000` and MSS 1460 (`None` → advertised 10000; `Windows Based` → 11680; `Solaris Based` → 10220, see T-32). Our loader must at least accept a symbol absent from the enum map without aborting and must log it.
4. T-38(a), the multi-seed comparison of a single bulk transfer, HAS been executed: `sim/validation/cases/tcp-transfer.md` is the case, 10 paired seeds, 8 statistics, 8 pass, and `sim/docs/tcp.md` "Validated against the reference simulator" has the numbers. Still not executed: T-38(b) the lossy variant, (c) HTTP with Nagle, (d) SACK vs Reno under loss — all three need a deterministic loss pattern on both sides, which the installation's `tcp_traffic_analyzer` (it drops by arrival sequence number) supplies on the reference side and our drop hook on ours.
5. From the implementation pass: `tcp_conn_tao_v3` (§6) is not ported — a node with
   `Acceleration.Accelerated Open = Enabled` logs a diagnostic and uses `tcp_conn_v3`. The TPAL
   layer and the UDP module (§12) belong to the `apps`/`udp` modules, so §9.1's TCP API is what
   our `tcp` module exposes (`netlab::tcp::TcpApi`); a test application in
   `sim/modules/tcp/tests` plays the TPAL role. IPv6 (`inet_support`) is accepted in the ICIs but
   only IPv4 addresses are implemented, and the VRF index is carried without being interpreted.
6. Our FSM engine refuses a re-entrant invocation of a process that is already on the invocation
   stack, where the reference kernel allows it. The model only needs it in one place — an
   application answering a *forced* status indication with a new command — and the model itself
   schedules those indications at the current time instead of forcing them (§9.2), so the
   difference is invisible in simulation time; an application built on our engine must issue the
   command from its own event (a zero-delay self interrupt) rather than from inside the
   indication.
7. **`TCP Connection.Congestion Window Size (bytes)` is written one extra time, at connection establishment** (our model writes it on reaching ESTABLISHED with the initial window; the reference writes it only when the window changes). `max`, `min` and `last` are unaffected; `count` is high by one and `mean` by -0.456 % on the `tcp-transfer` operating point. Left unfixed on purpose — it is a change to this module's observable output and wants its own test. Measured in sim/docs/tcp.md issue 14, which also tabulates two further write-count differences of a *different* shape (`TCP Connection.Flight Size (bytes)`: 871 vs 609 writes at the server and 482 vs 3 at the client, with the peak exact on both; global `TCP.Segment Delay (sec)`: 616 vs 617 samples).
8. **The client takes one more round-trip-time measurement than the reference, on the acknowledgement of its own FIN, and the sample is zero** (the slow-timer granularity of 0.5 s makes a 50 ms round trip 0 ticks, so the smoothed estimate is multiplied by `1 - rtt_gain`). The sender's own 16 samples agree to all 17 printed digits on both sides, so this is specific to a FIN acknowledged inside one timer tick. Whether the reference clamps such a sample to one tick or does not measure a FIN at all cannot be told from its single sample: it needs a scenario where a DATA segment is acknowledged inside one tick. Measured in sim/docs/tcp.md issue 15.
