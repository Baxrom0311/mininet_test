# Behaviour specification: UDP, TPAL, application layer and traffic generators (OPNET Modeler 14.5 parity)

Status: implementation-ready behaviour spec, clean-room. Everything below was learned by inspecting
the real OPNET 14.5.A standard model library on this machine (`~/opnet_std/std/`, read-only) with
`strings`, `grep`, `sed` and a small Python tokenizer for the binary attribute tables, plus the study
notes in `docs/opnet-study/`. No OPNET code, comments or documentation text is reproduced; only names,
numbers, orderings and behaviour described in my own words.

Verification legend used on every fact:

- `[F: <file>]` the fact was read in that file (generated C `.pr.c`, `.ex.c`, `.h`, or the strings /
  decoded attribute table of a binary `.pr.m`, `.nd.m`, `.pk.m`, `.ic.m`).
- `[inferred]` not stated literally anywhere; deduced from several files or from use sites.
- `[UNVERIFIED]` could not be confirmed with the available tooling; implement as stated but flag in tests.
  (Second pass 2026-12-08: every item previously marked `[UNVERIFIED]` or `[inferred]` was re-checked
  against the install and resolved; none remain. Third pass 2026-12-08, independent fact-check: ~70
  concrete facts re-verified against the install; corrections are marked `[corrected]`.
  Fourth pass 2026-12-09, while implementing the `udp` module: the UDP and TPAL sections were
  re-read against `rip/rip_udp_v3.pr.c`, `rip/udp_dgram_sup.ex.c`, `tpal/tpal_v3.pr.c` and
  `tpal/tpal_intf_udp_v3.pr.c` line by line; eight corrections, also marked `[corrected]`, and a
  new section 5.8 for the C++ interface. Sections 6-15 were not revisited.)

All paths below are relative to `~/opnet_std/std/`.

## Table of contents

1. Scope and architecture
2. Process / module inventory
3. Node models: `ethernet_wkstn_adv`, `ethernet_server_adv`, `ethernet_station_adv`
4. UDP: process `rip_udp_v3` (module `udp`)
5. TPAL: `tpal_v3` and `tpal_intf_udp_v3` (transport adaptation layer), and 5.8 the C++ transport
   interface the application module codes against
6. Application layer common machinery (`gna` packet, ICIs, ports, session model)
7. `gna_clsvr_mgr` (the `application` module root process: client manager + server)
8. `gna_profile_mgr` (one child per running profile)
9. Standard application managers and clients (FTP, Email, Print, Database, Remote Login, HTTP)
10. Voice and Video Conferencing (calling and called parties, MOS)
11. Custom Application (tasks, phases) — manager-level behaviour
12. Configuration objects: Application Config, Profile Config, Task Config (attribute tables + defaults)
13. Node-level application attributes
14. Voice encoder table and MOS environment table
15. Traffic generators: `simple_source`, `bursty_source`, `ethernet_mac_interface`, `sink`
16. Master statistics table
17. Timers, constants and formulas (summary)
18. RFC comparison and known OPNET simplifications
19. Acceptance tests
20. Files inspected
21. Corrections and implementation notes from the `apps` module (wave 3)
22. Corrections from the wave-3 adversarial review of the `apps` module

---

## 1. Scope and architecture

The OPNET application stack on an end node is a chain of processor modules joined by packet streams:

```
application (gna_clsvr_mgr)  <-- profiles, application managers, servers (all child processes)
      |  tpal_req / tpal_ind ICIs, remote interrupts; app packets on streams
tpal (tpal_v3)               <-- one child "transport interface" per attached transport
      |  udp_command_inet ICI + wrapper packet          |  tcp_command ICI + data
udp (rip_udp_v3)                                        tcp (tcp_manager_v3)
      |  inet_encap_req / inet_encap_ind ICI
ip_encap (ip_encap_v4)  --  ip (ip_dispatch)  --  arp  --  mac (ethernet_mac_v2)  --  pt_tx/pt_rx
```
`[F: ethernet/ethernet_wkstn_adv.nd.m strings; rip/rip_udp_v3.pr.c; tpal/tpal_v3.pr.c]`

Key design points that an implementation must reproduce:

1. Applications never talk to UDP/TCP directly; they talk to TPAL with a symbolic server name (the
   TPAL "address" of the destination node, by default the node name) and a service name (the
   application definition name). TPAL resolves names, picks servers, assigns ports and converts to
   transport commands. `[F: tpal/tpal_v3.pr.c open state; applications/tpal_app_support.ex.c]`
2. Every application packet is a `gna` packet whose header fields are all 0 bits wide; the simulated
   size is set explicitly to the application payload (bytes x 8, minimum 8 bits). Request/response
   semantics are carried in those zero-width fields. `[F: applications/gna.pk.m decoded; tpal_app_support.ex.c]`
3. The server side is generic: it copies the request packet (preserving the request's stamp time),
   resizes it to the response size and sends it back after a CPU service time. Clients compute
   response times as `now - stamp time of the request`. `[F: applications/gna_clsvr_mgr.pr.c process_request/svc_compl]`
4. Timing is driven by distribution strings (`exponential (720)`, `constant (0)`, symbolic names like
   `End of Profile`) parsed by the `oms_dist` package; symbolic "infinite"/"special" values are
   encoded as negative constants (-100, -1000, see section 8). `[F: include/gna_mgr.h]`

## 2. Process / module inventory

| Process model | Where it runs | Role |
|---|---|---|
| `rip_udp_v3` | module `udp` of every IP host/router node | UDP socket layer: port table, encapsulation into `udp_dgram_v2`, demux to the stream of the owning application `[F: rip/rip_udp_v3.pr.c]` |
| `tpal_v3` | module `tpal` | Transport Protocol Adaptation Layer root: TPAL address, service registry, OPEN dispatch to transport interfaces `[F: tpal/tpal_v3.pr.c]` |
| `tpal_intf_udp_v3` | child of `tpal_v3` | UDP session emulation on top of connectionless UDP: ephemeral ports, passive binding, session matching, per-session statistics `[F: tpal/tpal_intf_udp_v3.pr.c]` |
| `tpal_intf_tcp_v3` | child of `tpal_v3` | same for TCP (not detailed here, see TCP spec) |
| `tpal_intf_ddp` | child of `tpal_v3` | "Direct Delivery" transport that bypasses all layers (stream index 10) `[F: tpal/tpal_v3.pr.c init]` |
| `tpal_intf_rsvp` | child of `tpal_v3` | RSVP hook, created once when TCP or UDP interface exists |
| `gna_clsvr_mgr` | module `application` | Root application process: parses node attributes, spawns profile managers, acts as the server for all services, CPU job queue `[F: applications/gna_clsvr_mgr.pr.c]` |
| `gna_profile_mgr` | child of `gna_clsvr_mgr` | One per profile instance: schedules application instances per operation mode / repeatability `[F: applications/gna_profile_mgr.pr.c]` |
| `gna_ftp_mgr`, `gna_ftp_cli` | children | FTP session scheduling / one TCP session per file `[F: applications/gna_ftp_mgr.pr.c, gna_ftp_cli.pr.c]` |
| `gna_email_mgr`, `gna_email_cli` | children | Email send/receive group scheduling / one session per group `[F: gna_email_mgr.pr.c, gna_email_cli.pr.c]` |
| `gna_print_mgr`, `gna_print_cli` | children | Print job scheduling / one session per file `[F: gna_print_mgr.pr.c, gna_print_cli.pr.c]` |
| `gna_database_mgr` | child | Database: one long session, entry/query transactions `[F: gna_database_mgr.pr.c]` |
| `gna_rlogin_mgr` | child | Remote login: one long session, echoed commands `[F: gna_rlogin_mgr.pr.c]` |
| `gna_http_mgr`, `gna_http_cli` | children | HTTP 1.0/1.1 page model: header page + inline objects, connection reuse, pipelining `[F: gna_http_mgr.pr.c, gna_http_cli.pr.c]` |
| `gna_voice_calling_mgr`, `gna_voice_called_mgr` | children | Voice call over RTP/UDP with talk-spurt/silence model, jitter and MOS `[F: gna_voice_calling_mgr.pr.c, gna_voice_called_mgr.pr.c, mos_support.ex.c]` |
| `gna_video_calling_mgr`, `gna_video_called_mgr` | children | Video conferencing frames both directions `[F: gna_video_calling_mgr.pr.c, gna_video_called_mgr.pr.c]` |
| `gna_custom_app_mgr`, `gna_task_mgr`, `gna_phase_mgr`, `gna_phase_cli`, `gna_conn_cli` | children | Custom application framework (tasks -> phases -> requests/responses over shared connections) `[F: gna_custom_app_mgr.pr.c, gna_task_mgr.pr.c, gna_phase_*.pr.c, gna_conn_cli.pr.c]` |
| `application_config` | utility node `Application Config` (`gna_attrib_definer_adv.nd.m`) | Parses "Application Definitions", "Voice Encoder Schemes", "Voice Conversation Environments", "MOS Advantage Factors" into global registries; 2 unforced states `parse -> parse2`, no transitions after `[F: applications/application_config.pr.c; gna_attrib_definer_adv.nd.m]` |
| `profile_config` | utility node `Profile Config` (`gna_profile_config_adv.nd.m`) | Parses "Profile Configuration"; states `init1 -> init2 -> parse` (all unforced, default transitions) `[F: applications/profile_config.pr.c]` |
| `task_config` | utility node `Task Config` (`gna_custom_task_config_adv.nd.m`) | Parses "Task Specification" into the "Task Descriptions" registry; single `init` state `[F: applications/task_config.pr.m strings]` |
| `simple_source` | any node, module type processor | Constant-format packet generator (traf_gen) `[F: traf_gen/simple_source.pr.m]` |
| `bursty_source` | `ethernet_station_adv` module `bursty_gen` | ON/OFF packet generator `[F: traf_gen/bursty_source.pr.m]` |
| `ethernet_mac_interface` | `ethernet_station_adv` module `eth_mac_intf` | Picks a random destination MAC for generated packets `[F: ethernet/ethernet_mac_interface.pr.m]` |
| `sink` | `ethernet_station_adv` module `sink` | Destroys packets and records Traffic Sink statistics `[F: docs/opnet-study/02 (sink.pr.c)]` |

Global registries (simulation-wide name -> pointer tables written by the config processes and read by
all nodes; `oms_data_def` package) `[F: gna_clsvr_mgr.pr.c, task_config.pr.m, mos_support.ex.c]`:
`"Application Descriptions"` (app name -> description), `"Application Names"` with key `"All Services"`
(list of all application names), `"Profile Descriptions"` (profile name -> profile), `"Task Descriptions"`,
`"Voice Encoder Schemes"` (scheme name -> encoder parameters). The MOS tables are read directly from the
node whose `model` attribute is `Application Config` (constant `MOS_MODEL_NAME`) `[F: include/mos_support.h]`.
Process registry (`oms_pr`) attributes used: `node objid`, `module objid`, `protocol` (`"udp"`,
`"ip_encap"`, `"mac"`), `node_type` (`"lan_mac"`), `Server Address` `[F: rip_udp_v3.pr.c; gna_app_support.ex.c]`.

## 3. Node models

### 3.1 `ethernet_wkstn_adv` and `ethernet_server_adv`

Both node models contain the same module set; they differ only in icon, documentation text and
palette keywords (`diff` of their string dumps shows no module/stream differences). `[F: ethernet/ethernet_wkstn_adv.nd.m, ethernet/ethernet_server_adv.nd.m]`

| Module | Type | Process model |
|---|---|---|
| `application` | processor | `gna_clsvr_mgr` |
| `tpal` | processor | `tpal_v3` |
| `tcp` | processor | `tcp_manager_v3` |
| `udp` | processor | `rip_udp_v3` |
| `rip` | processor | `rip_v3` |
| `rsvp` | processor | `rsvp` |
| `dhcp` | processor | `dhcp_mgr` |
| `ip_encap` | processor | `ip_encap_v4` |
| `ip` | processor | `ip_dispatch` |
| `arp` | processor | `ip_arp_v4` |
| `CPU` | processor | `server_mgr` (attributes: Compatibility Mode = Simple CPU, Resource Parameters = Single Processor, background utilization = None) |
| `mac` | queue | `ethernet_mac_v2` |
| `hub_rx_0_0` / `hub_tx_0_0` | pt_rx / pt_tx | packet format `ethernet_v2`, data rate from link |

Packet streams (names where the file gives them; module pairing inferred from the process code that
discovers streams through the process registry): `ip_encap_to_rsvp` (src 6 -> dest 0) and
`rsvp_to_ip_encap` (src 0 -> dest 6); `hub_rx_0_to_mac0` (rx stream 0 -> mac input 2),
`mac_to_hub_tx_00` (mac output 2 -> tx 0); unnamed streams for application<->tpal, tpal<->tcp,
tpal<->udp, tcp<->ip_encap, udp<->ip_encap, rip<->udp, dhcp<->udp, ip_encap<->ip, ip<->arp, arp<->mac.
Every process locates its neighbour streams at run time (registry lookup + `oms_tan_neighbor_streams_find`
or by walking its own output streams), so the simulator must expose "which stream index connects
module A to module B" at init. `[F: rip_udp_v3.pr.c init exit; tpal_v3.pr.c init exit; ethernet_wkstn_adv.nd.m strings]`

### 3.2 `ethernet_station_adv`

Modules: `eth_mac_intf` (`ethernet_mac_interface`, processor), `bursty_gen` (`bursty_source`,
processor), `sink` (`sink`, processor), `mac` (`ethernet_mac_v2`, queue), `hub_rx0` (pt_rx),
`hub_tx0` (pt_tx). Streams: generator -> interface -> mac -> tx; rx -> mac -> interface -> sink.
Statistic wires: `point-to-point receiver.busy` -> mac instat 1, `point-to-point transmitter.busy` ->
mac instat 0. Node attributes: `Ethernet Parameters` (mac.MAC Parameters, default `Default (Host)`),
`Highest Destination Address` (default `Maximum Dest Address`), `Lowest Destination Address`
(default `Minimum Dest Address`), `Traffic Generation Parameters` (see section 15). `[F: ethernet/ethernet_station_adv.nd.m strings]`

## 4. UDP: process `rip_udp_v3`

### 4.1 Role and state

The `udp` module runs process model `rip_udp_v3` (historical name; it is the generic UDP used by every
node). It keeps a list of "transmission control blocks" (one per bound local port) with: application
module id, application stream index, local port, and a flag whether the application uses the
`udp_command_inet` (InetT_Address) ICI or the older `udp_command_v3` (IPv4 int) ICI.
`[F: rip/rip_udp_v3.pr.c header block and SVs]`

Other state: an outgoing ICI of format `inet_encap_req`, two pre-created application ICIs
(`udp_command_v3`, `udp_command_inet`), the next ephemeral port counter (initial 255), input/output
stream indices to `ip_encap`, LAN-model bookkeeping, four statistic handles. `[F: rip_udp_v3.pr.c]`

### 4.2 State table

| State | Forced? | Enter purpose | Exit purpose |
|---|---|---|---|
| `init` | unforced (initial) | create TCB list and ICIs; port counter = 255; register in process registry with attribute `protocol = "udp"`; register higher-layer protocol label `"udp"` with IP (protocol number 17); schedule a self interrupt at the current time (code 0) so that `ip_encap` has time to register; register the four `UDP.*` statistics | on the self interrupt: discover the `ip_encap` process of the same node through the registry and record the input and output stream indices to it |
| `idle` | unforced | nothing | record interrupt type, stream (if stream interrupt) or code (otherwise) and the installed ICI |
| `CREATE` | forced | handle a CREATE_PORT command (4.3) | - |
| `SEND` | forced | encapsulate and send one datagram (4.4) | - |
| `ARRIVE` | forced | receive one datagram from IP (4.5) | - |

Transitions `[F: rip_udp_v3.pr.c]`:

| From | To | Condition (in words) |
|---|---|---|
| init | idle | default (after the self interrupt) |
| idle | CREATE | remote interrupt with code `UDPC_COMMAND_CREATE_PORT` (1) |
| idle | SEND | stream interrupt on any stream other than the one from `ip_encap` |
| idle | ARRIVE | stream interrupt on the stream from `ip_encap` |
| CREATE/SEND/ARRIVE | idle | default |

There is no default transition out of `idle`: any other interrupt (e.g. a remote command 2 or 3, or a
self interrupt) is a model error. Commands 2 (SEND) and 3 (RECEIVE) exist in the API header but are not
used; sending is done by a stream interrupt carrying an installed ICI. `[F: include/udp_api.h; rip_udp_v3.pr.c]`

### 4.3 CREATE_PORT (socket bind)

Input ICI fields read: `strm_index`, `local_port`, `inet_support`, and `rem_port` only on LAN nodes.
Rules `[F: rip_udp_v3.pr.c CREATE state]`:

1. If a TCB with the requested local port exists: set ICI `status` = `UDPC_IND_EADDRINUSE` (2), write a
   "port in use" log entry, no TCB created.
2. Otherwise, if `local_port` is `-1` (unspecified) assign an ephemeral port. Quirk to reproduce
   exactly: the counter is post-incremented inside the test, so the port handed out is one past the
   first free counter value. With no other bindings the sequence of assigned ports is 256, 258, 260, ...
   (counter starts at 255; test 255 free -> counter 256 -> port 256; next call tests 256 busy, 257 free
   -> counter 258 -> port 258; and so on). `[F: rip_udp_v3.pr.c]`
   Two consequences of the same post-increment, both reproduced and tested `[corrected]`:
   - the assigned port is one past the last port that was *tested*, so the port actually handed out
     is itself never tested for being free. If that value is already bound (because an application
     bound a low port explicitly), a second TCB appears on the same port; since the lookup returns
     the first match, the duplicate can never receive a datagram. Example: bind 256 and 257
     explicitly, then ask for any port -> 256 again (counter 255 is free, so the scan stops at once),
     and the next automatic port is 259.
   - the assigned port is **not** written back into the ICI. Only `status` and (when it was
     unspecified) `strm_index` are. An application that passes `local_port = -1` therefore cannot
     learn which port it got; the standard library never needs to, because TPAL and the routing
     protocols always pass the port they want. Our tests read the port table instead.
3. If `strm_index` is 0 (unspecified) the stream from the UDP module to the requesting module is
   located and its `src stream` attribute becomes the TCB stream index; it is also written back into
   the ICI. If no such stream exists the simulation is aborted with a configuration log.
4. A TCB {requesting module, stream, port, inet flag} is appended; ICI `status` = `UDPC_IND_SUCCESS` (1).
5. LAN nodes additionally register the connection with the LAN model (`llm`) unless the port is 520 (RIP).

The requesting process reads `status` back from the same ICI after the forced remote interrupt returns
(synchronous call semantics of `op_intrpt_force_remote`). `[F: tpal/tpal_intf_udp_v3.pr.c open_process]`

### 4.4 SEND (application -> IP)

Triggered by a packet arriving on an application stream with an installed `udp_command_*` ICI.
`[F: rip_udp_v3.pr.c SEND state]`

1. Payload size `S` in bits = total size of the arriving packet. If `S > 524216` bits
   (`(65535-8)*8`, `UDPC_MAX_PAYLOAD`) the packet is destroyed and a "payload too large" log is written.
2. Read ICI: `inet_support`; `rem_addr` and `src_addr` (InetT_Address pointers if inet, else IPv4
   ints; an IPv4 `src_addr` of `-16843010` = IPC_ADDR_INVALID means "let IP pick the outgoing
   interface address"); `rem_port`, `local_port`, `local_minor_port`, `connection_class`,
   `Type of Service`, `src_mac_addr` (int64), `routing instance` (int32), `strm_index` (reused as the
   outgoing interface index for multicast/DHCP).
3. Create a `udp_dgram_v2` packet, put the payload in field `data`, fill the `fields` structure:
   `src_port = local_port`, `src_minor_port = local_minor_port`, `dest_port = rem_port`,
   `length = 8 + S/8` (integer division, bytes, header included), `checksum = 0` (never computed).
4. Statistics: `UDP.Traffic Sent (Packets/Sec)` += 1 and `UDP.Traffic Sent (Bytes/Sec)` += `length`
   (bytes including the 8-byte header); each is immediately followed by an extra sample of 0.0 (this
   "write value then write 0" idiom is used so that sum/time bucket statistics are computed correctly;
   every rate statistic in this spec uses it).
5. Fill the `inet_encap_req` ICI: `dest_addr`, `src_addr`, `connection_class`, `Type of Service`,
   `src_mac_addr`; `vrf_index` only if routing instance != -1. If the remote port is 520, 521, 1985 or
   698 and the destination is multicast: `multicast_major_port = strm_index`,
   `multicast_minor_port = local_minor_port`. Else if remote port is 546 (DHCPv6 client):
   `out_intf_index = strm_index`.
6. Install the ICI and send the datagram with a forced (zero-delay) send on the output stream to `ip_encap`.

### 4.5 ARRIVE (IP -> application)

`[F: rip_udp_v3.pr.c ARRIVE state]`

1. Take the datagram from the `ip_encap` stream. Statistics: `UDP.Traffic Received (Packets/Sec)` += 1,
   `UDP.Traffic Received (Bytes/Sec)` += total size / 8 (header included), each followed by 0.0.
2. From the installed `inet_encap_ind`/`ip_encap_ind_v4` ICI read `dest_addr` (freed, unused),
   `src_addr` (becomes the remote address), `Type of Service`, `interface_received`,
   `incoming_intf_index`; destroy that ICI.
3. `rem_port = fields.src_port`, `local_port = fields.dest_port`.
4. Look up the TCB by `local_port`. If none: write a "datagram discarded, unknown port" log and destroy
   the datagram. No ICMP Port Unreachable is generated.
5. Otherwise fill the application ICI (`udp_command_inet` if the TCB's inet flag is set, else
   `udp_command_v3` with IPv4 ints): `rem_addr`, `interface received`, `Type of Service`, `rem_port`,
   `local_port`, `incoming_intf_index`; install it; extract the `data` payload and send it with a forced
   send on the TCB's stream index; destroy the UDP header packet.

### 4.6 Packet format `udp_dgram_v2`

| Field | Type | Bits | Content |
|---|---|---|---|
| `fields` | structure | 64 | struct {src_port, src_minor_port, dest_port, length, checksum}; only the 64-bit size is on the wire (8-byte RFC 768 header). `src_minor_port` is a pseudo field (LAN sub-port), not part of the wire size |
| `data` | packet | inherited | the application payload |

`[F: rip/udp_dgram_v2.pk.m decoded; include/udp_dgram_sup.h; rip/udp_dgram_sup.ex.c]`

The structure's constructor initialises `src_port = -1`, `dest_port = -1`, `length = 0`,
`checksum = 0`; `src_minor_port` is not initialised there and is only ever set by the SEND state.
`[F: rip/udp_dgram_sup.ex.c udp_dgram_fdstruct_create]` `[corrected]` In our build that field holds
its format default (0) until SEND writes it, which it does on every datagram - nothing is ever read
out of a recycled packet body. It must stay that way: packet bodies come from a per-partition pool,
so a value that depended on allocation history would depend on the partitioning.

Our representation: `fields` is one 64-bit unsigned field (the wire header's size) and the five
numbers are *pseudo fields* of declared width 0, which hold a value of unrestricted range but add
nothing to the packet's size. That required `netlab::packet` to allow zero-width integer fields,
which the application-layer `gna` format needs anyway (section 6.1). `data` is a packet-kind field
whose size is inherited from the payload, so a datagram is `64 + payload` bits.

### 4.7 ICIs

`udp_command_v3` (application <-> UDP, IPv4 form) `[F: rip/udp_command_v3.ic.m]`:

| Field | Type | Default | Meaning |
|---|---|---|---|
| `strm_index` | int | 0 | application stream index; 0 = let UDP discover it |
| `rem_addr` | int (IPv4) | unset | remote address |
| `rem_port` | int | -1 | remote port |
| `local_port` | int | -1 | local port, -1 = assign |
| `status` | int | 0 | CREATE result (0 none, 1 success, 2 address in use) |
| `connection_class` | int | 0 | passed to IP |
| `Type of Service` | int | 0 | ToS/DSCP passed to IP |
| `interface received` | int | unset | (receive) IPv4 address of the receiving interface |
| `local_minor_port` | int | unset | LAN sub-port |
| `src_addr` | int | -16843010 | source address override; default = let IP choose |
| `inet_support` | int | 0 | 0 = IPv4 ints |
| `src_mac_addr` | int | -1 | virtual MAC (VRRP/HSRP) |
| `incoming_intf_index` | int | unset | (receive) incoming interface index |
| `routing instance` | int | -1 | VRF index |

`udp_command_inet` differs only in: `rem_addr`, `interface received`, `src_addr` are structures
(InetT_Address pointers), `inet_support` default 1, `incoming_intf_index` default -50. `[F: rip/udp_command_inet.ic.m]`

**The defaults in these tables are part of the contract between udp, ip and the application layer,
and `packet::FieldDef` has no default-value support**: a fresh record zero-initialises every field,
so an ICI created with a bare `op_ici_create` and only partly filled would carry 0 where the
reference has -1, -50, -16843010, 1 or 32, and the reader cannot tell the difference. Every module
that creates one of these ICIs therefore creates it with `formats::create_ici(name)`
(`netlab/udp/formats.hpp`), which applies the declared defaults of the format. The udp and tpal
models do; the ip and application modules must too.

`inet_encap_req` (UDP -> ip_encap) `[F: ip/inet_encap_req.ic.m]`: `connection_class` 0, `dest_addr`
struct, `multicast_major_port`, `Type of Service` 0, `src_addr` struct NIL, `RSVP Packet Route Info`
NIL, `multicast_minor_port` 0, `TTL` 32, `ECN` 0, `out_intf_index` -50, `version` 6, `src_mac_addr` -1,
`vrf_index` -1. (`ip_encap_req_v4` is the same with int addresses, `version` 4, `src_addr` -16843010.)

`inet_encap_ind` / `ip_encap_ind_v4` (ip_encap -> UDP) `[F: ip/inet_encap_ind.ic.m, ip/ip_encap_ind_v4.ic.m]`:
`src_addr`, `interface_received`, `iface_mtu`, `iface_reliability`, `iface_load`, `iface_speed`,
`Type of Service` 0, `major_port_received`, `minor_port_received`, `congestion_experienced` 0,
`dest_addr`, `incoming_intf_index` -50, `vrf_index` -1.

### 4.8 UDP constants and well-known ports used by UDP itself

`UDPC_COMMAND_CREATE_PORT 1`, `SEND 2`, `RECEIVE 3`; `UDPC_IND_NONE 0`, `SUCCESS 1`, `EADDRINUSE 2`;
`UDPC_STRM_INDEX_UNSPEC 0`, `NET/NODE/PORT_UNSPEC -1`; max payload 524216 bits; header 8 bytes.
Ports special-cased: 520 (RIP), 521 (RIPng), 1985 (HSRP), 698 (OLSR; `OLSRC_UDP_PORT` in
`manet/olsr_rte.pr.m`, RFC 3626 section 3), 546 (DHCPv6 client, RFC 3315/8415). `[F: include/udp_api.h;
rip_udp_v3.pr.c; manet/olsr_rte.pr.m]` `[corrected]`

## 5. TPAL

### 5.1 `tpal_v3` root process

Attribute: `Address` on the `tpal` module, promoted at the node as `Server Address` (servers) or
`Client Address` (workstations), default `Auto Assigned` (= the node's *hierarchical* name, so two
nodes of the same name in different subnets get different TPAL addresses). `[F: ethernet_wkstn_adv.nd.m / ethernet_server_adv.nd.m strings]`
A TPAL address identifies one node: a name already held by another tpal module ends the simulation
(the reference renumbers an entry it had chosen automatically and ends the simulation for two
statically configured duplicates; ours ends it in both cases, because an automatic address is the
node's hierarchical name and therefore already unique). `[F: tpal_v3.pr.c tpal_address_resolve]`

States `[F: tpal/tpal_v3.pr.c]`: `pre_init` (unforced, the initial state), `pre_init_0..3` (unforced
waits used by other transports), `init` (unforced), `wait` (unforced), `reg`, `open`, `error_trap`, `req`
(forced).

`[deviation]` Our `TpalRoot` has seven states, not eleven: the five `pre_init*` stages are a chain of
self interrupts at the same simulation time whose only observable effect is *when* the process
registry entry appears, and we publish it in the `begsim` executive instead (one round earlier than
the reference's `pre_init_0`). Every model of this project publishes in `begsim` and discovers one
round later, which is what makes discovery independent of the order in which same-time events of
different partitions run; staging the publication later would make an application's discovery of
`tpal` depend on that order. The `req -> error_trap` transition and the `error_trap` behaviour below
*are* implemented.

| From | To | Condition |
|---|---|---|
| init | wait | self interrupt (scheduled at init time to let IP configure) |
| wait | reg | installed ICI is a `tpal_serv_reg` and code is `TPALC_CMD_SERV_REG` (4) |
| wait | open | installed ICI is a `tpal_req` and code is `TPALC_CMD_OPEN` (1) |
| wait | req | `tpal_req` with another code, or an RSVP registration ICI |
| wait | error_trap | unknown ICI format |
| req | error_trap | the request names a transport that is not attached |
| reg/open/error_trap/req | wait | default |

`error_trap` forwards the interrupt to a transport interface child it can still identify: first the
interface of the transport module the interrupt came from, then the interface whose protocol name
matches the ICI's `Protocol` field. This is what keeps a data request with a stale or unusable
`Session ID` from stranding its packet at the head of the input stream, where the *next* send on
that module would pick it up instead of its own packet. If no transport can be identified at all, a
log entry is written and the packet of a stream interrupt is destroyed. `[F: tpal_v3.pr.c error_trap]`

Init exit behaviour: read `Address`; walk all output streams. A neighbour module that has not
registered in the process registry, or registered without a `protocol` attribute, is an application
(record {module id, stream index}). A neighbour with a `protocol` attribute is a transport: look up its
interface process model (`tcp` -> `tpal_intf_tcp_v3`, `udp` -> `tpal_intf_udp_v3`, `aal` ->
`tpal_intf_aal5_v2`, plus fr, x25, ncp, fc), create that child with the transport record as parent
memory and invoke it with the TPAL address string; a protocol attached twice is an error. When TCP or
UDP exists, create one `tpal_intf_rsvp` child and an extra `ddp` (Direct Delivery) transport record on
stream index 10. A node is "connected" if it has a radio or bus transmitter or at least one
point-to-point transmitter with a link. `[F: tpal_v3.pr.c init exit]`

`reg` state: builds a service record {host = own TPAL address, protocol (aal5/aal2 -> "aal"), port,
service name, popularity, server type (standalone 0 / LAN 1), tpal object, node object, subnet
(`net_id`), ip mode} and appends it to the global service list if the protocol is attached,
otherwise logs and drops it. A record that matches an existing one in *every* field is **not**
appended: the standard models register the same row more than once (once per server process), and a
duplicate would count twice in the popularity-weighted draw and double that host's chance.
`[F: tpal_v3.pr.c reg state, tpal_serv_reg_entry_add; include/tpal.h]`

`open` state: reads Protocol, Remote Address, Service, Remote Port, flags. An *empty* Remote Address
-> "random host" with a log (`TpalC_Host_Unspec` is not empty: it is a host name of its own, see
5.8.4). Random host specs are resolved with a popularity-weighted server selection
(`tpal_serv_select`: a U(0, total popularity) draw walked over the matching registered services, i.e.
weights = the `Popularity` each server registered, which is the server's `Selection Weight` sub-attribute
of `Supported Services`, default 10 (7.3) `[F: tpal_v3.pr.c tpal_serv_select; gna_clsvr_mgr.pr.c conf_read]`;
nodes that are not connected resolve to themselves). `tpal_serv_select` skips, before it adds anything
to the weight total:
* a service whose node's IP mode is not compatible with this node's (an IPv4-only client never draws
  an IPv6-only server; a dual-stack node is compatible with both). The mode is `tpal_ip_mode_get` of
  the serving node, recorded on the service record at registration time. `[F: tpal_v3.pr.c:243-247, 1057]`
* a stand-alone server on this node itself (a node never serves itself),
* and, for `Random, Local` / `Random, Remote`, a server whose **subnet** (`net_id`, the parent of the
  parent of the tpal module) does or does not equal this node's. "Local" is the same subnet, never
  the same node, so in a flat network every server is local and a `Random, Remote` open finds
  nothing. `[F: tpal_v3.pr.c:281]`

For an active open with a service name and a unicast host, the global service list must contain an
entry with the same host and protocol whose service name matches **and whose port is the one the
request asked for**: a registration that names a real port is only accepted when `Remote Port` equals
it, and only a registration with an unspecified port lets the registry decide the port
`[corrected]` (the earlier wording said the registered port is adopted whenever the request's port
differs or is unspecified; the reference requires equality, because one service may be offered on
several ports - a custom application spawns passive clients on further ports - so the request
decides which one it wants). An entry whose service name differs is still accepted when its port
equals the requested one. Otherwise a "host not found" log is written and the transport is NOT
invoked (the application then sees Session ID = NIL and destroys itself). **An application therefore
has to pass the service's port**, which the standard models take from the well-known service table
(6.3). Passive opens and opens with explicit ports always invoke the transport interface process,
passing the application record of the interrupt source. `[F: tpal_v3.pr.c open state]`

Event/command constants `[F: include/tpal.h]`: commands OPEN 1, CLOSE 2, ABORT 3, SERV_REG 4,
CLOSE_CONFIRM 5, REMOTE_DATA_REQUEST 6. Event codes are bit masks: REQ 0x01, IND 0x02, CONF 0x04,
FIN_RECEIVE 0x08, OPEN 0x10, DATA 0x20, CLOSE 0x40, ABORT 0x80. Hence `TPALC_EV_IND_OPEN` = 0x12,
`IND_DATA` 0x22, `IND_CLOSE` 0x42, `IND_ABORT` 0x82, `IND_FIN_RECEIVE` 0x0A, `CONF_OPEN` 0x14,
`CONF_CLOSE` 0x44, `REQ_OPEN` 0x11, `REQ_DATA` 0x21, `REQ_CLOSE` 0x41, `REQ_ABORT` 0x81. Open flags:
ACTIVE 1, PASSIVE 2, EXPEDITED_DATA 4. Broadcast address strings `"broadcast"`, `"mpls_broadcast"`.
Ephemeral ports start at 1024. Sim attribute `Distribution Outcome Loop Limit` default 1024.

ICI `tpal_req` (application -> TPAL, also reused as the per-session request ICI) `[F: tpal/tpal_req.ic.m]`:

| Field | Type | Default |
|---|---|---|
| `Transport ID` | structure | NIL (filled by TPAL) |
| `Session ID` | structure | NIL (filled by TPAL; NIL after open = failure) |
| `flags` | int | - (ACTIVE/PASSIVE) |
| `Application ID` | structure | NIL (opaque session pointer of the application) |
| `Remote Address` | structure | NIL (TPAL address string of destination, or unspecified/random) |
| `Service` | structure | NIL (service name string) |
| `Remote Port` | int | - |
| `Local Port` | int | - |
| `Protocol` | structure | - (`"tcp"`, `"udp"`, `"ddp"`, ...) |
| `Type of Service` | int | 0 |
| `Sess Type` | int | 0 (1 active, 2 passive) |
| `AAL Type` | int | 5 |
| `RSVP Parameters` | structure | NIL |
| `Application Type` | int | -2 |
| `Want Indication` | int | 1 | `[ours]` |

`Want Indication` is a field of ours, not one of the reference's fourteen: the reference passes the
"schedule a confirmation" flag as a C argument of its `open_process` function, which an ICI-only
interface cannot do. 1 (the default, and what the reference's OPEN state passes) = schedule
`TPALC_EV_CONF_OPEN` once the session exists.

ICI `tpal_ind` (TPAL -> application) `[F: tpal/tpal_ind.ic.m]`: `Session ID` 0, `Application ID` 0,
`flags` 0, `Remote Address` 0, `Remote Port` 0, `Sess Type` 0, `Application Type` -1,
`interface received` int (no declared default; ours defaults to -16843010, the invalid IPv4
address, so that an indication for a session that has not received a datagram reads as "no
interface" instead of as 0.0.0.0).

ICI `tpal_serv_reg` (server -> TPAL) `[F: tpal/tpal_serv_reg.ic.m; gna_clsvr_mgr.pr.c]`, in the
file's field order `[corrected]`: `Protocol`, `Service Name`, `Port` 0, `Popularity` 0.0,
`Server Type`.

`udp_command_v3` and `udp_command_inet` also differ in field order, not only in field types:
the v3 form has `local_minor_port`, `src_addr`, `inet_support`, while the inet form has
`local_minor_port`, `inet_support`, `src_addr`. `[corrected]`

### 5.2 `tpal_intf_udp_v3` (UDP session emulation)

State variables: transport record (stream to UDP, module id), local address map entry, session list,
current ephemeral port (starts 1024), 10 statistic handles, session counters, multicast flag.
`[F: tpal/tpal_intf_udp_v3.pr.c SVs]`

| State | Forced? | Purpose |
|---|---|---|
| `init` | unforced (initial) | enter: read the TPAL address passed by the parent, schedule a self interrupt (IP addresses are not ready yet). exit: register the TPAL address -> node IP address mapping in the global TPAL address table, publish the session list in module memory (for RSVP), bind the stream from the UDP module to this child process, register the 10 `UDP.Session*` statistics, counters = 0 |
| `wait` | unforced | exit: classify the event (below) |
| `open` | forced | process OPEN request (5.3) |
| `data_snd` | forced | application data -> UDP (5.4) |
| `data_rcv` | forced | UDP data -> application (5.5) |
| `ind` | forced | swallow "nonspecific" indications; warn on others |
| `req` | forced | CLOSE/ABORT requests (5.6) |

Event classification in `wait` `[F: tpal_intf_udp_v3.pr.c wait exit]`: the reference splits on the
invocation mode. One branch (a stream interrupt arriving on the stream from UDP, which the child
has taken over by registering itself for that stream port) is a DATA indication: the
wrapper packet is taken from the UDP stream, the inner application packet is field 0, and the
session is looked up from the `udp_command_inet` ICI fields `rem_addr`, `rem_port`, `local_port`
(and `interface received`). No matching session -> the inner packet is destroyed, event =
nonspecific indication. The other branch carries everything coming from the application: a stream
interrupt = DATA request with `Session ID` from the installed ICI; a remote interrupt with code
OPEN = OPEN request, CLOSE/ABORT = CLOSE/ABORT request (Session ID from the ICI); a remote
interrupt whose source is the UDP module is unexpected and warns.
Transitions: DATA request -> data_snd; OPEN request -> open; DATA indication -> data_rcv; any other
indication or an open confirmation -> ind; any other request -> req; all return to wait.

`[corrected]` The DIRECT/INDIRECT labels of those two branches cannot be taken at face value: an
OPEN reaches the child through `op_pro_invoke` from `tpal_v3` and would land in the same branch as
the port-registered stream interrupt, where the code warns and produces an unknown event. What the
two branches really distinguish is *where the interrupt came from*, and that is observable: an
interrupt of type stream whose source is the transport module is data from UDP, anything else is a
request from an application. Our implementation classifies on (interrupt type, interrupt source),
which needs no stream port registration, and the TPAL root forwards a stream interrupt coming from
a transport module to that transport's interface child (state `xport`) in place of the port
registration.

### 5.3 OPEN processing

`[F: tpal_intf_udp_v3.pr.c open_process]`

1. Resolve the destination: an IP multicast group string (only if the node has multicast enabled) or
   `"broadcast"`/`"mpls_broadcast"` are accepted directly; otherwise the TPAL address is looked up in
   the global address map; unknown -> `Session ID` = NIL in the request ICI, log "no TPAL address".
2. Local port: if unspecified, scan from the ephemeral counter. The loop raises the counter
   *before* the first test (`for (orig = cur++; cur != orig; cur++)`), so with the counter starting
   at 1024 the first port handed out is **1025**, and the sequence is 1025, 1026, 1027, ...
   `[corrected]` (the spec's acceptance test 8 previously said 1024 then 1025). The counter wraps
   back to 1024 past the maximum. A port is usable if no OPEN session uses it. While scanning, the
   first CLOSED **ACTIVE** session record found is recycled *whatever port it holds*, and the open
   adopts that record's port rather than the counter's value `[corrected]` (the earlier wording tied
   the recycling to the port under test). If the port was specified, a CLOSED PASSIVE record with
   that port is recycled instead.
   NetLab adaptation: ours erases the record at the end of the CLOSE handling instead of keeping
   it CLOSED for recycling. The observable behaviour is the same - a packet or a close for a
   session that is gone is refused either way - and neither the per-packet lookups nor the memory
   grow with the number of sessions the run has ever opened. See section 22.
3. Session record flags: OPEN; ACTIVE if the request flag is ACTIVE; a passive open is marked BOUND if
   another passive session already exists on the same local port (UDP never un-binds ports, so one
   bind per port). `rem_addr`, `rem_port`, `Type of Service`, application stream and module, local port
   are stored; session counters (`Number of Sessions over UDP`) incremented.
4. A `udp_command_inet` ICI is created once per session; its `rem_addr` points at the session's remote
   IP; `rem_port`, `local_port`, `Type of Service` are set.
5. If not BOUND: install that ICI and force a remote interrupt `UDPC_COMMAND_CREATE_PORT` on the UDP
   module; if `status` != success the session is removed and `Session ID` = NIL (+ "open failed" log).
   The session counters incremented in step 3 are **not** given back: `UDP.Number of Sessions over
   UDP` stays one too high for every open whose port was already bound. That is a defect of the
   reference, and a 1:1 rebuild reproduces it (it is pinned by a test). `[F: tpal_intf_udp_v3.pr.c:711-731]`
6. Fill the request ICI (`Transport ID`, `Session ID`, `Remote Address`, `Local Port`), create the
   session's `tpal_ind` ICI with **only** these four fields - `Session ID`, `Application ID`,
   `Sess Type`, `Application Type` - and, when an indication is wanted (`Want Indication`), install
   that ICI, schedule a remote interrupt `TPALC_EV_CONF_OPEN` to the application module at the
   current time and write `UDP.Number of Sessions over UDP`. Both the confirmation and that one
   statistic sample hang off the same flag in the reference, so an open that asks for no
   confirmation writes no sample either. There is no handshake delay for UDP: an active UDP
   "session" is established instantly.
   The session's `tpal_ind` ICI lives as long as the session and is amended in place: `Remote
   Address` and `Remote Port` are written only when a passive session adopts its peer (5.5), and
   `interface received` only when a datagram is delivered (5.5). An open confirmation therefore
   carries no remote address - at that moment the session's ICI does not have one - and a recycled
   session record keeps whatever its ICI held before. `[F: tpal_intf_udp_v3.pr.c:758-768]`

### 5.4 Data send

`[F: tpal_intf_udp_v3.pr.c data_snd, data_send]`

- The session must be OPEN (else warn, destroy). If the session has no destination yet (its remote
  address is `TpalC_Host_Unspec`), `Remote Address`/`Remote Port` are taken from the request ICI;
  still unknown -> `op_sim_end`: a model that sends on a session with no destination is mis-wired,
  and dropping the packet would leave the scenario's statistics quietly wrong.
  `[F: tpal_intf_udp_v3.pr.c:1641-1645, tpal_intf_udp_error]`
- The request ICI gets `Remote Address`, `Remote Port`, `Type of Service` written back.
- Multicast destination: one send. Broadcast: one copy per active, non-loopback, addressed IP interface
  to that interface's subnet broadcast address (MPLS hello gets an LDP id per interface). Unicast: one send.
- Per send: `UDP.Session Send Rate (packets)` += 1, `(bytes)` += size/8, `(packets/sec)` 1 then 0,
  `(bytes/sec)` size/8 then 0. If the packet is an unsegmented `gna` packet its `command` field is
  read. The application packet is wrapped in a new zero-size packet (field 0 = the application packet)
  so that TPAL has its own creation timestamp, and the wrapper is sent with a forced send to UDP with
  the session's `udp_command_inet` ICI installed.
- If `command` was CLOSE_CONFIRM (5): the session is closed locally (UDP has no close), a remote
  interrupt `TPALC_EV_IND_CLOSE` is scheduled to the application at the current time, session counters
  decremented and `Number of Sessions over UDP` written. RSVP start/stop hooks are invoked for IPv4
  active sessions when RSVP parameters are present.

### 5.5 Data receive

`[F: tpal_intf_udp_v3.pr.c sess_from_port, data_rcv]`

Session matching, in order over the session list: an OPEN session with equal local port, remote port
and remote host (TPAL address from the address map, or equal IP when the map fails because of NAT);
or an OPEN multicast session with equal ports; otherwise an OPEN passive session (remote port
unspecified) on that local port is a candidate — and because the scan records the candidate without
breaking, it is the **last** such session on the port, not the first `[corrected]`. A `gna` CLOSE
command in a packet of at most 8 bits arriving for an unused passive session is a stray packet and is
discarded with a warning (the size test is what lets a multi-tier application send data together
with a CLOSE). If a passive candidate is used: its
`Remote Address`/`Remote Port` are set in both ICIs - this is the only place the session's
indication ICI learns its peer - the session adopts the sender as its destination (`"NAT Address"`
string if the TPAL address is unknown) and its UDP ICI `rem_port` is set.

The sender's TPAL name is only looked up when it is needed: a session whose remote IP address
already equals the datagram's source matches without it, so the simulation-wide address map is not
consulted once per datagram on an established session. The lookup itself is an index lookup, not a
scan of the map. `[ours; the reference walks its address list]`

In `data_rcv`: set `interface received` (IPv4 address, or invalid for IPv6) in **that session's**
`tpal_ind` ICI - it is session state, not a per-process variable. Then, if a passive session was
just adopted, mark it OPEN, if its ToS is -1 ("as requested by client") copy the ToS from the UDP
ICI, and schedule a remote `TPALC_EV_IND_OPEN` to the application. `[corrected]` The reference
writes `interface received` *after* scheduling that indication, but its ICIs are shared by pointer
and the indication is delivered later in the same instant, so the application reads the new value
either way; our ICI is copied into the scheduled interrupt, so the write has to come first for the
application to see what OPNET shows it. Always: install the session ICI,
write `UDP.Session Delay (sec)` = now - creation time of the wrapper packet (i.e. TPAL-to-TPAL latency
including UDP/IP/MAC queueing and transmission), `Session Receive Rate (packets)` += 1, `(bytes)` +=
size/8, per-second variants with trailing 0, then send the inner packet on the session's application
stream (normal send) and destroy the wrapper.

### 5.6 CLOSE / ABORT request

Clear OPEN; if RSVP was started invoke the RSVP interface; schedule `TPALC_EV_IND_CLOSE` to the
application at the current time (for **both** CLOSE and ABORT: a connectionless session has nothing
to abort, and `TPALC_EV_IND_ABORT` is never scheduled by this interface); decrement session counts and write `Number of Sessions over UDP`.
A CLOSE on an already closed session is ignored with a warning. `[F: tpal_intf_udp_v3.pr.c req state]`

### 5.7 TPAL UDP statistics

All `OPC_STAT_LOCAL`, on the `tpal` module: `UDP.Number of Sessions over UDP`, `UDP.Session Send Rate
(packets)`, `(bytes)`, `(packets/sec)`, `(bytes/sec)`, `UDP.Session Receive Rate (packets)`, `(bytes)`,
`(packets/sec)`, `(bytes/sec)`, `UDP.Session Delay (sec)`. The TCP/ATM/FR/X25/NCP/DDP interfaces register
the same ten names with their own group prefix. `[F: tpal_intf_udp_v3.pr.c init; op_stat_reg grep over tpal/*.pr.c]`

## 5.8 The C++ transport interface (`netlab::udp`, library `netlab_udp`)

This is the contract the application module codes against. It is deliberately small and meant to
stay stable; everything else in `netlab::udp` is implementation. Header `netlab/udp/tpal.hpp`,
constants in `netlab/udp/constants.hpp`, formats in `netlab/udp/formats.hpp`.

### 5.8.1 Setting a scenario up

```cpp
packet::Status register_udp(process::Network& net);
```
Registers the packet and ICI formats and the process models `rip_udp_v3`, `tpal_v3` and
`tpal_intf_udp_v3`, and clears the simulation-wide TPAL tables. Called once, before the topology is
built. A node is then wired `application -> tpal -> udp -> ip_encap`, each pair joined by a stream
in each direction; the models discover their neighbours, so no stream index is fixed by convention.

### 5.8.2 Session handles

```cpp
using SessionId = std::uint64_t;                  // 0 == kNoSession == invalid
constexpr SessionId make_session_id(ObjId transport_module, std::uint32_t seq);
constexpr ObjId     session_transport(SessionId s);
```
A handle is the transport module's objid in the high half and a per-interface counter in the low
half. It is never a pointer, so nothing a result depends on can be derived from an address, and it
carries its transport, so a later send or close needs no second handle. The reference model passes
the session's C pointer in the ICI's `Session ID` field; we pass this integer in the same field.

### 5.8.3 The five calls

All five run inside an application process's executive and name the node's `tpal` module by objid.

```cpp
KpResult<ObjId> tpal_module_of(ObjId module);                  // the node's tpal module
KpStatus tpal_register_service(ObjId tpal, const ServiceRegistration&);
KpResult<OpenResult> tpal_open(ObjId tpal, const OpenRequest&);
KpStatus tpal_send(ObjId tpal, SessionId, packet::Packet,
                   std::string remote_address = {}, int remote_port = TPALC_PORT_UNSPEC);
KpStatus tpal_close(ObjId tpal, SessionId);
KpStatus tpal_abort(ObjId tpal, SessionId);
KpResult<Indication> tpal_indication();                        // the current interrupt's tpal_ind
```

```cpp
struct ServiceRegistration {
    std::string protocol = "tcp";     // the transport the service runs over
    std::string service_name;         // the application definition name
    int    port = TPALC_PORT_UNSPEC;
    double popularity = 10.0;         // the server's Selection Weight
    int    server_type = TPALC_SERVER_STANDALONE;
};

struct OpenRequest {
    std::string protocol = "udp";
    std::string remote_address;       // a TPAL address, "" = weighted random server of `service`,
                                      // "broadcast" / "mpls_broadcast", or a multicast group
    std::string service;              // service name, "" = none (then a port must be given)
    int  remote_port = TPALC_PORT_UNSPEC;
    int  local_port  = TPALC_PORT_UNSPEC;
    int  flags = TPALC_OPT_ACTIVE;    // or TPALC_OPT_PASSIVE
    int  type_of_service = 0;         // -1 on a passive open = "as requested by the client"
    int  sess_type = 0;               // 1 active, 2 passive; echoed in every indication
    int  application_type = -2;
    std::uint64_t application_id = 0; // the application's own opaque key, echoed back
    bool want_indication = true;      // schedule TPALC_EV_CONF_OPEN on success
};

struct OpenResult {
    SessionId   session = kNoSession;
    int         local_port, remote_port;
    std::string remote_address;       // the server TPAL actually resolved
    bool ok() const { return session != kNoSession; }
};

struct Indication {                   // the fields of the tpal_ind ICI
    int event;                        // the TPALC_EV_* interrupt code; 0 for a data delivery
    SessionId session;
    std::uint64_t application_id;
    std::string remote_address;
    int remote_port, sess_type, application_type;
    std::int32_t interface_received;  // IPv4 integer, -16843010 when not IPv4
};
```

### 5.8.4 What the application sees

- The reserved `remote_address` values are the constants of `netlab/udp/constants.hpp`, with the
  reference's own spellings `[corrected]`: `TpalC_Host_Random` = `"Random TPAL Host"` (a weighted
  random server of the service), `TpalC_Host_Random_Local` = `"Random, Local TPAL Host"`,
  `TpalC_Host_Random_Remote` = `"Random, Remote TPAL Host"`, plus `TPALC_BROADCAST_ADDRESS` =
  `"broadcast"` and `TPALC_MPLS_BROADCAST_ADDRESS` = `"mpls_broadcast"`. An application compares
  against the constants, never against a literal. The reference compares the application's pointer
  against its own globals, so a node that happened to be *called* "Random TPAL Host" would still be
  found there and would not be here; naming a node after one of these strings is not supported.
- `TpalC_Host_Unspec` = `"Unspecified TPAL Host"` is **not** in that list: it is a host name of its
  own, registered in the address map with the invalid IP address, and it is what a **passive** open
  names - "this session has no destination yet". The session's remote address stays that string
  until the first datagram arrives and the session adopts its sender (5.5). An *empty*
  `remote_address` is a third thing again: it means "I named no destination", and TPAL turns it
  into `TpalC_Host_Random` with a log entry.
- `remote_port` must be the port the server registered the service on (5.1); the standard models
  take it from the well-known service table of section 6.3. An open for a service with an
  unspecified or different port is refused with a "host not found" log entry.
- `tpal_open` is synchronous: TPAL and the transport interface run nested inside the call (a forced
  remote interrupt) and the answer is read back out of the request ICI, so `ok()` already says
  whether the session exists. A failed open leaves no record behind. For UDP the session is usable
  at once; for a connection-oriented transport an application must still wait for
  `TPALC_EV_CONF_OPEN` before relying on it, so the portable idiom is: check `ok()`, then act on
  the confirmation.
- Indications arrive as **remote interrupts** whose code is `TPALC_EV_CONF_OPEN`,
  `TPALC_EV_IND_OPEN` or `TPALC_EV_IND_CLOSE`, each with the session's `tpal_ind` ICI installed;
  read it with `tpal_indication()`. A UDP session never reports `TPALC_EV_IND_ABORT`
  `[corrected]`: `tpal_abort` on a connectionless session produces `TPALC_EV_IND_CLOSE`, like
  `tpal_close`, so an application that waits for IND_ABORT waits forever.
- An indication carries only what the session's `tpal_ind` ICI holds at that moment (5.3 step 6):
  an open confirmation has `Session ID`, `Application ID`, `Sess Type` and `Application Type` but
  no remote address or port, and `interface_received` reads as the invalid IPv4 address until a
  datagram has been delivered on that session. The address TPAL resolved for an active open is in
  the `OpenResult`, not in the confirmation.
- `want_indication = false` opens the session without scheduling `TPALC_EV_CONF_OPEN`; it also
  skips the `UDP.Number of Sessions over UDP` sample, because the reference writes that statistic
  in the same branch (5.3 step 6).
- Data arrives as a **stream interrupt** with the same ICI installed: `op_pk_get(intrpt().strm)`
  gives the application packet, `tpal_indication()` says which session it belongs to.
- A server registers each service once and then opens one **passive** session per service on the
  service's port, with `remote_address = TpalC_Host_Unspec`. The first datagram to that port establishes the session, which produces
  `TPALC_EV_IND_OPEN` immediately before the data interrupt; from then on the session has a
  destination and `tpal_send` can answer on it.
- Ordering trap worth knowing: `tpal_send` is a scheduled stream interrupt, while `tpal_close` is a
  forced remote request that takes effect at once. Closing in the same executive in which data was
  queued therefore **loses that data** (the send finds the session closed, warns and destroys the
  packet). A connectionless application ends a session the way the standard models do: by setting
  the last packet's `command` field to `TPALC_CMD_CLOSE_CONFIRM`, which closes the session in order
  with the data and schedules `TPALC_EV_IND_CLOSE`. There is a test for both behaviours.

### 5.8.5 What `netlab::udp` expects of the `ip` module

The udp module finds the layer below through the process registry and talks to it with ICIs, so the
two modules only need to agree on these names:

- the `ip_encap` process registers itself with `oms_pr_process_register` and sets the registry
  attributes `protocol = "ip_encap"`, `node objid`, `module objid`, and - for TPAL's address map -
  `primary address`, the text form of the node's primary IP address. Until it does, a node may
  state the latter as the node attribute `Primary IP Address`.
- the udp process registers itself the same way with `protocol = "udp"` and, in place of the
  reference's `Inet_Higher_Layer_Protocol_Register ("udp", IpC_Protocol_Udp)` call, publishes
  `higher layer protocol = 17`. IP finds the handler of a protocol number by discovering the
  processes of the node and matching that attribute.
- downwards: a `udp_dgram_v2` packet on the stream to `ip_encap` with an `inet_encap_req` ICI
  installed, whose fields are as in section 4.4 step 5. Addresses are the **text form** of the
  address in a `String` field, `""` meaning NIL/invalid (`ip_encap_req_v4` carries the IPv4 integer
  form instead, with -16843010 for invalid).
- upwards: the datagram on the stream from `ip_encap` with an `inet_encap_ind` (or
  `ip_encap_ind_v4`) ICI installed, from which udp reads `src_addr`, `interface_received`,
  `Type of Service` and `incoming_intf_index`.
- `netlab::udp` does not fragment, compute a checksum or report an ICMP error; all of that is the
  ip module's business, exactly as in the reference model.
- **every ICI of these formats is created with `formats::create_ici(name)`**, never with a bare
  `op_ici_create`: our field definitions carry no default values, so the declared defaults of
  section 4.7 (`src_addr` NIL / -16843010, `src_mac_addr` -1, `routing instance` / `vrf_index` -1,
  `incoming_intf_index` / `out_intf_index` -50, `TTL` 32, `version` 6 or 4, `inet_support` 1,
  `rem_port` / `local_port` -1) only reach the reader when the creator applies them.

Two more rules the layers above and below share, both of them about simulation time:

- **The simulation-wide TPAL tables answer by simulation time.** A TPAL name or service
  registration becomes visible to a reader *strictly after* the simulation time at which it was
  written. Partitions execute events of the same simulation time concurrently, so a registration
  and a lookup at one instant would otherwise resolve in thread-timing order and the result would
  depend on the partition count. The consequence for a scenario: a session cannot be opened at the
  very instant the server registers its service (or at time 0, when the address map is built) - one
  picosecond later is enough, and the standard profile start times are seconds away. The rule holds
  as long as the run-ahead cap `NetworkConfig::end_lookahead` is 0, which is the process module's
  default; a positive cap lets a partition run ahead of a write it should have seen.
- An application opens a session **after** time 0. At time 0 the address map is still being built
  by the nodes' own init executives.

Open points, to be closed when the ip module lands: TPAL's broadcast open sends one copy to the
limited broadcast address instead of one per interface subnet broadcast (it has no interface table
yet), "is this node multicast enabled" is read as the node toggle `Multicast Mode` (default on)
instead of `ip_rte_node_multicast_enabled` over the interface table, and a node's IP mode (used by
the random-server choice, 5.1) is derived from its one primary address, so no node is dual-stack
yet. The reference's "connected node" rule (a node with no radio, bus or linked point-to-point
transmitter resolves a random-host open to itself) is not implemented either: there is no
transmitter inventory to walk before the ethernet and ip modules land, and a link-less node
therefore just fails to find a server.

## 6. Application layer common machinery

### 6.1 The `gna` packet format

All fields are 0 bits wide; the total size is set explicitly (payload bytes x 8, minimum 8 bits). Header
fields are modelling data only. `[F: applications/gna.pk.m decoded; tpal_app_support.ex.c app_pkt_create]`

| Field | Type | Default | Meaning |
|---|---|---|---|
| `service type` | int | 0 | `GnaT_Application_Type` of the request (custom 0, database 1, email send 2, email recv 3, ftp get 4, ftp put 5, http 6, print 7, remote login 8, video 9, voice 10, ace 11) `[F: include/gna_api.h]` |
| `command` | int | 0 | 0 none, 2 CLOSE, 5 CLOSE_CONFIRM, 201 SETUP, 202 CONNECT |
| `response count` | int | 0 | number of responses the server must generate |
| `response size` | double | 0 | size in bits of each response (after conversion by the sender) |
| `echo required` | int | 0 | 1 = server first echoes the request at the request's size (remote login) |
| `app name` | structure | unset | application definition name (string) |
| `voice attributes` | structure | unset | called-party parameters at call setup (ours: a string, see section 21 item 12) |
| `trans_sess_ptr` | int | 0 | - |
| `video attributes` | structure | unset | called-party video parameters (ours: a string, see section 21 item 12) |
| `list of sizes` | structure | unset | list of per-response sizes in bytes (email receive, remote login, HTTP cache) |
| `type_of_request` | int | -4 | -2 entry, -3 query, -4 unspecified (database) |
| `response delay` | double | 0 | explicit server processing time (custom application); negative = use server CPU |
| `source prohandle`, `end marker`, `task index`, `phase index`, `custom app name`, `hit rate`, `request index` | - | - | custom-application plumbing (`custom app name` and `hit rate` are **not** carried by our format: back-end custom applications and the web cache are open items) |
| `dest server name`, `http obj name`, `http pkt id`, `http command` | - | - | HTTP (cache, object group statistics, command) |
| `application_info` | structure | unset | copy of the sender's application descriptor |
| `apptrack_id` | int | unset | application delay tracking id |

Packet creation helper (`app_pkt_create`): size and response size are rounded up to whole bytes,
multiplied by 8, clamped to at least 8 bits; fields `response count`, `response size`, `service type`,
`echo required`, `command`, `application_info`, `apptrack_id` are set; the request ICI `flags` is
reset to 0. `[F: tpal_app_support.ex.c]`

### 6.2 Segmentation

Every sender compares the packet's total size in bits to the node's `Application: Segment Size`, which
is expressed in **bits** (module attribute unit `bits`, default `64,000` = 8,000 bytes; menu 32,000 /
64,000) `[F: gna_clsvr_mgr.pr.m attribute table; gna_clsvr_mgr.pr.c Segment Size read, used unconverted]`.
If larger, the packet is pushed through a segmentation buffer and segments of exactly the segment size
in bits are removed (last one smaller), e.g. a 50,000-byte FTP file = 400,000 bits -> six 64,000-bit
segments + one 16,000-bit segment = 7 packets; each segment's field 0 (`service type`) is set so the server can classify it. Receivers
reassemble with a reassembly buffer and only process the complete packet. Statistics are written for
the complete application packet on both ends - the client calls its `sent_traffic_stats_write`
*before* segmenting (one bytes sample of the whole packet and one packets sample of 1) and its
`received_traffic_stats_write` only for the reassembled packet; the server does the same on arrival.
The one exception is the server's response path, which writes `Bytes_Sent` once for the whole
response and `Pkts_Sent` once per segment `[F: gna_ftp_cli.pr.c, gna_database_mgr.pr.c,
gna_video_calling_mgr.pr.c, gna_http_cli.pr.c, gna_clsvr_mgr.pr.c svc_compl]` `[corrected]`.
`[F: gna_database_mgr.pr.c app_pk_to_tpal_send; gna_clsvr_mgr.pr.c svc_compl/arrival]`

### 6.3 Well-known service ports and names

| Service | Port | Service name constant |
|---|---|---|
| FTP | 20 | `"Ftp"` |
| Remote login | 23 | `"Remote Login"` |
| Email | 25 | `"Email"` |
| HTTP | 80 | `"Http"` |
| Video | 100 (`GNAC_PORT_BASE`) | `"Video Conferencing"` |
| Database | 101 | `"DB Query Application"` / `"DB Entry Application"` |
| Print | 102 | `"Print"` |
| Custom application | 103 (transport port default 450) | `"Custom Application"` |
| Voice | 104 | `"Voice"` |
| Voice multicast | 105 | - |

In practice the service name registered with TPAL is the application definition name (e.g.
`"Web Browsing (Heavy HTTP1.1)"`), and the port is the one above. `[F: include/gna_api.h; gna_clsvr_mgr.pr.c conf_read; gna_sup_passive_conn_ici.ic.m]`

Interrupt codes between client processes and the manager `[F: include/gna_api.h]`: `GNAC_IND_SESS_CLOSED` 1,
`GNAC_REQ_SESS_ABORT` 2, `GNAC_IND_SESS_ABORTED` 3, `GNAC_TRANS_COMP_IND` 4, `GNAC_MODEL_REQUEST_TIME` 5,
`GNAC_IND_SESS_OPEN_FAILED` 6. Session type: 1 active, 2 passive.

### 6.4 Session open helper

`tpal_app_session_open` creates a `tpal_req` ICI, installs it, sets for an active session `flags` =
ACTIVE, `Local Port` unspecified, `Remote Port` = service port, `Remote Address` = selected server name
(or "random host" if none); for a passive session `flags` = PASSIVE, `Remote Address` unspecified,
`Local Port` = service port, `Remote Port` unspecified. Then `Service`, `Sess Type`, `Application ID`
(pointer to the caller's session record), `Protocol`, `RSVP Parameters`, `Type of Service`, `AAL Type`,
and `Application Type` for `"Voice"`/`"Video Conferencing"`; finally a forced remote interrupt
`TPALC_CMD_OPEN` to the `tpal` module. The caller reads `Session ID` from the same ICI: NIL means the
open failed and the client process destroys itself after an "open failed" log. `[F: tpal_app_support.ex.c; gna_ftp_cli.pr.c]`

Server selection: `app_server_name_select` draws U(0,1) and walks the application's actual-server list
accumulating normalised selection weights until the sum reaches the draw. `[F: tpal_app_support.ex.c]`

Distribution helpers: `tpal_dist_positive_outcome` redraws until the outcome is > 0 (up to the
simulation attribute `Distribution Outcome Loop Limit`, default 1024, then aborts with a log);
`tpal_dist_nonnegative_outcome` requires >= 0. Scaled loading (`oms_dist_scaled_load_from_string(str,
1/scaling_factor)`) multiplies interarrival outcomes by `1/scaling_factor`. `[F: tpal_app_support.ex.c; gna_ftp_mgr.pr.c]`

Traffic scaling: simulation attributes `Traffic Scaling Mode` (0 = All Traffic, 1 = Background Traffic
only) and `Traffic Scaling Factor` (double, default 1.0). Only mode All Traffic affects applications.
`[F: tpal_app_support.ex.c; include/gna_support.h]`

## 7. `gna_clsvr_mgr`

### 7.1 State table

| State | Forced? | Purpose |
|---|---|---|
| `init` | unforced (initial) | lower-layer synchronisation: schedule a self interrupt at t = 0 with code -1 six times in a row (count `GNAC_LOWER_LAYER_INIT_INTRPT_COUNT` = 6), then one with code -2; also resets the global custom-manager index to 0 |
| `start` | unforced | enter: read `Cache Hit Rate` (>= 0 enables web caching), create job/server lists and the HTTP session table, register `Cache.Hit Rate` (local and global), parse Destination Preferences for ACE, register ACE tiers, enable the end-of-simulation interrupt, schedule self code -3. exit (on -3): initialise lists; read `Segment Size`; create SAR buffers; register `Server Performance.Load (tasks/sec)`, `Load (requests/sec)`, `Task Processing Time (sec)`; read the server configuration (7.3); register each service with TPAL and open one passive session per distinct (protocol, port); spawn passive voice/video clients; parse client profiles (7.4) and schedule profile starts; start SIP, H.323, traffic engine, application demand, phase manager, RTP services; register source/destination preferences and multicast groups |
| `wait` | unforced | exit: dispatch the interrupt (7.2) |
| `open` | forced | a remote client connected to one of our passive sessions |
| `close` | forced | TPAL close/abort indication for a server session: clean the session |
| `svc_compl` | forced | a CPU job finished: send response(s) |
| `spawn_profile` | forced | self interrupt with profile index: schedule the next repetition and create a `gna_profile_mgr` |
| `destroy_profile` | forced | process interrupt from a profile manager that ended |
| `remote_profile` | forced | a remote custom manager asks this node to start a profile for one custom application |
| `rtrv_complete` | forced | HTTP cache: a fetched object completes a pending client request |
| `client_closed` | forced | HTTP cache: remove a client session |
| `arrival` | forced | packet for a passive (server) session |
| `ace` | forced | ACE task client spawn request |

Transitions `[F: gna_clsvr_mgr.pr.c]`:

| From | To | Condition |
|---|---|---|
| init | init | self interrupt, code -1 |
| init | start | self interrupt, code -2 |
| start | wait | default (after the -3 self interrupt) |
| wait | open | remote interrupt, code `TPALC_EV_IND_OPEN` (0x12) |
| wait | close | remote interrupt, code `TPALC_EV_IND_CLOSE` (0x42) or `TPALC_EV_IND_ABORT` (0x82) |
| wait | svc_compl | process interrupt, code `OMSC_JOB_COMPLETE` (resource package) |
| wait | spawn_profile | self interrupt with 0 <= code < 100000000 |
| wait | destroy_profile | process interrupt with code >= 100000000 (`GNAC_PROFILE_END_OFFSET`) |
| wait | remote_profile | process interrupt, code 0 |
| wait | rtrv_complete | process interrupt, code -6 |
| wait | arrival | stream interrupt, session type != active, and the packet was not pre-dispatched (not voice/video) |
| wait | client_closed | process interrupt, code -7 |
| wait | ace | code is an ACE client spawn request |
| wait | wait | default |
| every forced state | wait | default |

### 7.2 Dispatch in `wait`

For remote and stream interrupts the installed ICI is inspected. SIP, H.323, "gna_sup" (custom
connections), traffic-engine and remote-storage interrupts are redirected to those processes. Otherwise
the ICI must carry `Application ID` (session pointer), `Sess Type`, `Application Type`. If the session is
active, or the application is voice/video with a non-open code, or ACE: the interrupt belongs to a
client child process; unless the code is SESS_CLOSED/OPEN_FAILED/MODEL_REQUEST_TIME, the child is
invoked directly (`op_pro_invoke`) and the interrupt is consumed (a stream packet for a dead client is
destroyed). Voice/video never go to `arrival`. Process, self and end-of-simulation interrupts carry no ICI.
`[F: gna_clsvr_mgr.pr.c wait exit]`

### 7.3 Server configuration and services

Node attribute `Application: Supported Services` (module attribute `Services`): rows {`Name`,
`Description`}. Name `"All Services"` enables every application defined in any Application Config
object (list from the `"Application Names"` registry) using the parameters of that row. Per row the
`Description` compound (symbol `Supported`) holds `Service Status` (Enabled/Disabled), `Processing
Speed` (bytes/sec, default 1,000,000; menu 10,000 / 100,000 / 1,000,000), `Overhead` (unit
`sec/request`, default `1E-06` = 1e-6 s; menu 1E-06 / 1E-03), `Selection Weight` (double, default 10;
read by `conf_read` as the service's popularity and registered with TPAL as `Popularity`, so it is the
weight used by `tpal_serv_select` when a client opens to a "random host") and `Type of Service`
(default symbol `As Requested by Client`: responses reuse the ToS/DSCP of the client's packets;
otherwise a fixed ToS/DSCP from the same menu as the application ToS, 12.1) `[F: gna_clsvr_mgr.pr.m
attribute table (hex-decoded); gna_clsvr_mgr.pr.c conf_read]` `[corrected: Selection Weight and Type of
Service were missing]`.
Node attribute `Application: Transport Protocol Specification` (module `Transport Protocol`, row 0)
holds the transport per application type. Field defaults (the `Default` symbol) `[F: gna_clsvr_mgr.pr.m
attribute table]`: `Custom Application Transport` = `TCP + UDP` (string `"tcp+udp"`: the server
registers two services, one `tcp` and one `udp`, for that application `[F: gna_clsvr_mgr.pr.c conf_read]`),
`Database Transport`, `Email Transport`, `Ftp Transport`, `Http Transport`, `Remote Login Transport`,
`Print Transport`, `Remote Storage Server Transport` = `TCP`; `Video Conferencing Transport`,
`Voice Transport` = `UDP` (also `X Windows Transport`, `Multi-tier Application Transport` for other
node families). The symbols `AAL5`, `Frame Relay`, `NCP`, `TCP`, `UDP`, `X25`, `None` set every
field to that one transport; menu strings map to protocol names tcp, udp, aal5, x25, fr, ncp, aal2,
`TCP + FC` -> `"tcp+fc_trans"` (also registered twice). Disabled services are
skipped; each enabled service gets a service record {name, protocol, port by type, popularity (=
`Selection Weight`), ToS, RSVP params} and server statistics are initialised (7.6). `[F: gna_clsvr_mgr.pr.c conf_read; ethernet_server_adv.nd.m strings; gna_app_support.ex.c]`

Service registration: `tpal_serv_reg` ICI with `Protocol`, `Service Name` (application name), `Port`,
`Popularity`, `Server Type`, forced remote interrupt `TPALC_CMD_SERV_REG` to the `tpal` module. Then
`gna_clsvr_mgr_open` creates a server session record (type passive, session id counter wrapping at
1073741823) and a `tpal_req` ICI with `flags` PASSIVE, `Application ID` = the session record,
`Remote Address` unspecified, `Remote Port` unspecified, `Service`, `Sess Type` 2, `Local Port` =
service port, `Protocol`, `Application Type`, `Type of Service`, `RSVP Parameters`; forced remote
`TPALC_CMD_OPEN`. Port 103 (custom) is skipped (custom uses its own connection layer). Only one passive
session is opened per distinct (protocol, port) even if several application names map to it (e.g. Light
and Heavy HTTP). `[F: gna_clsvr_mgr.pr.c start exit, open()]`

### 7.4 Client-side parsing

`[F: gna_clsvr_mgr.pr.c gna_client_params_parse, gna_client_profile_parser, gna_client_actual_servers_parse]`

1. Read `Supported Profiles` (or `LAN Supported Profiles`): rows {`Profile Name`, `Traffic Type`
   (percent discrete; rows with Traffic Type != 100 are skipped as background-only), `Application Delay
   Tracking` (optional), `Number of Clients` (LAN only, -1 = all workstations)}.
2. Read `Segment Size`; create the global information block {local tpal module, segment size, active
   custom instance counter + statistic `Custom Application.Active Custom Application Instance Count`}.
3. For each profile name look up `"Profile Descriptions"`; missing -> log "missing profile" (unless the
   name is `None`). Each profile becomes one `GnaT_Nam_Profile` (per LAN client one copy); statistic
   dimension indices per application type are incremented per (profile, application) pair, except that
   LAN copies share the index.
4. Per application row of the profile: the transport protocol string is read from the node's
   `Transport Protocol` row for that application type; the symbolic server name comes from the
   application description (HTTP: from the first page row's `Location`); RSVP parameters are read; then
   `Destination Preferences` is scanned for a row whose `Symbolic Name` equals the symbolic server and
   whose `Application` equals the application name or `"All Applications"`: its `Actual Name` table
   rows {`Name`, `Selection Weight`} become the server list with weights normalised to sum 1. No match
   -> server count 0 (sessions then open to a "random host" selected by TPAL by popularity).
5. Finally all profiles are started (7.5). The function returns whether any delay tracking is enabled.

### 7.5 Profile scheduling (clsvr side)

`[F: gna_clsvr_mgr.pr.c gna_nam_profiles_start, gna_next_profile_schedule, gna_profile_spawn, gna_profile_destroy]`

- Start: for each profile i: start time = outcome of the profile's `Start Time` distribution
  (remotely invoked profiles: 0); if `start < sim duration` schedule a self interrupt at `now + start`
  with code i; repetition count `rep_index` = outcome(`Number of Repetitions`) + 1, or infinite when
  the distribution is absent (`Unlimited`).
- On the start interrupt (`spawn_profile`): `gna_next_profile_schedule`: if `rep_index > 0`: profile
  duration = outcome(`Duration`) or `sim_duration - now` if absent (`End of Simulation`); `rep_index--`;
  if `Repetition Pattern` is Concurrent and `rep_index > 0` schedule the next start at
  `now + outcome(Inter-repetition Time)` if < sim duration. Then `gna_profile_spawn` creates the shared
  memory {profile, node name, profile instance index, end code = offset + i, own process handle},
  creates and invokes `gna_profile_mgr`.
- On the end interrupt (`destroy_profile`): for Serial repetition with `rep_index > 0` schedule the
  next start at `now + outcome(Inter-repetition Time)` if < sim duration. Remotely invoked profiles are
  removed from the active list instead.
- Simulation duration is the simulation attribute `duration` (default 1000 if missing). `[F: gna_app_support.ex.c]`

### 7.6 Server request processing

`[F: gna_clsvr_mgr.pr.c arrival, process_request, service_time_compute, svc_compl, close_packet_send, stat_initialize, stats_update]`

Arrival: segments are reassembled; a complete packet yields `command`, size, `type_of_request`,
`service type`, `response count`, `echo required`, `app name`, `custom app name`/`hit rate` (the last
two are not carried by our `gna` format: back-end custom applications and the web cache are open items,
see section 21 items 12 and 17) `[corrected]`.

- A 1-byte (8-bit) packet with `command` = CLOSE is an explicit application close: it is destroyed and a
  CLOSE_CONFIRM packet is sent (format `gna`, size 64 bits, `command` 5) with the session ICI installed.
- `command` = CLOSE on a data packet marks the session "application close received"; the CLOSE_CONFIRM
  is sent when the last job of the session completes (or immediately if no job is created).
- Response generation: if `echo required`: first response = copy of the request at the request size;
  further responses (count) with sizes from `list of sizes` (bytes x 8) if present. Else if `response
  count` > 0: one response copy with size `response size` (or first element of `list of sizes` x 8),
  remaining count decremented and queued; else no response.
- Service time (seconds) for application A with processing speed P (bytes/sec) and overhead
  distribution O: `O + size / (8 P)` where size (bits) is the response size for FTP Get, Email Receive,
  Database Query and HTTP, and the request size otherwise. O is `normal(overhead, overhead^2/100)` if
  overhead > 0, else constant 0. Custom application: `response delay` field unless negative ("Use Server
  CPU" -> CPU formula with the response size); an application with a back-end custom application has
  service time 0. A service time that ends after the simulation end writes a warning log.
- Statistics on arrival: `Bytes_Rcvd` (size/8) and `Pkts_Rcvd`, both once per **complete**
  (reassembled) request, not per segment `[corrected]`.
- If (service time >= 0 or command != 0) and a response exists: a job {service time, response count,
  response packet, command, arrival time} is appended to the session job list and inserted in the CPU
  resource (`Oms_Resource_Job_Insert`, service time = computed) — the CPU module decides when it
  completes (Simple CPU: contention already modelled -> completes exactly after the service time; the
  `CPU Resource Parameters` attribute `Task Contention Mode` = `Contention Already Modeled` by default).
  Otherwise the job is done immediately: `Server Performance.Task Processing Time (sec)` = 0, and a
  CLOSE_CONFIRM if command = CLOSE.
- `Load (requests/sec)` is a **job-occupancy step**, not an instantaneous pair `[corrected]`:
  `gna_clsvr_mgr_job_create` writes 1.0 to `Server Performance.Load (requests/sec)` and to the
  per-application `Load (requests/sec)`, and `gna_clsvr_mgr_job_destroy` - which runs after the service
  time elapsed and the response went out - writes 0.0 to both. A server with a 0.05 s service time
  therefore shows load 1 for 0.05 s, where a value-then-0.0-at-the-same-instant pair would show none
  `[F: gna_clsvr_mgr.pr.c job_create, job_destroy]`.
- `svc_compl`: locate the job by id; take the response packet; response size = its size; if more
  responses remain (`resp_count-- > 0`): the next response is a copy with size from `list of sizes` or
  the same size, its service time = `response_size / (8 P)` (no overhead) for standard apps, and it is
  re-inserted into the CPU; the last response's `end marker` may notify a custom manager. Response
  size <= 0 is forced to 16 bits. Statistics `Bytes_Sent` = size/8, then the packet is segmented and
  sent (`Pkts_Sent` per segment) on stream 0 (to TPAL) with the session ICI installed. When the job is
  complete: if an application close was received and this was the last job (or the job carried the
  CLOSE command) send CLOSE_CONFIRM; write `Server Performance.Task Processing Time (sec)` = now - job
  arrival time, and the per-application `Task Processing Time (sec)`; remove the job. Both samples are
  written **once per completed job**, not once per response packet `[corrected]`: a multi-response
  application (email receive, remote login, an HTTP cache list) keeps one job alive across all of its
  responses and the job is only destroyed when the last one has left `[F: gna_clsvr_mgr.pr.c svc_compl,
  the `job_ptr->result == OPC_NIL` branch]`.
- `open` state: `no_of_act_sess++` and `Server Performance.Load (tasks/sec)` = count; per-application
  `Load (sessions/sec)` = count; for a passive session another passive session for the same service is
  opened immediately (not for voice, video, ACE). The `close` state writes the per-application
  `Load (sessions/sec)` with the **undecremented** count and only then does `no_of_act_sess--` and
  writes `Server Performance.Load (tasks/sec)`, so on a close the per-application gauge lags the global
  one by one `[corrected]` `[F: gna_clsvr_mgr_session_cleanup: stats_update (.., Num_Sess, (double)
  no_of_act_sess, ..) precedes no_of_act_sess--]`. Despite its name the statistic is a gauge of the
  server sessions currently open (not a cumulative count and not a rate).

Per-application server statistics (dimensioned, annotation = application name, local): group
`"Server <T>"` where T is `Remote Login`, `Email`, `Ftp`, `DB`, `Http`, `Print`: `Traffic Received
(bytes/sec)`, `Traffic Received (packets/sec)`, `Traffic Sent (bytes/sec)`, `Traffic Sent (packets/sec)`
(not for Print - `gna_clsvr_mgr_stat_initialize` guards both sent statistics with
`strcmp (app_type, "Print")`, so a Print server registers neither of them), `Load (sessions/sec)`,
`Load (requests/sec)`, `Task Processing Time (sec)`; DB also
groups `Server DB Entry` and `Server DB Query` with the same names minus `Load (sessions/sec)`. Global:
`<G>.Traffic Sent (packets/sec)`, `(bytes/sec)`, `Traffic Received (packets/sec)`, `(bytes/sec)` where G is
`Remote Login`, `Email`, `Ftp`, `HTTP`, `Print` (received only), and `DB Entry`/`DB Query`.
`[F: gna_clsvr_mgr.pr.c stat_initialize]`

### 7.7 Remote profile invocation

A custom manager on another node can request (process interrupt code 0 with an ICI carrying `Profile
Name`, `End Time`, `application repetition index`, `profile repetition index`, `application row index`)
that this node runs one custom application of a profile once; the profile is parsed with longevity
"kill immediately", duration = the given end time, and its end is scheduled after 1e-7 s
(`Invoked_Profile_Duration` in the manager; the profile manager itself uses 1e-4). `[F: gna_clsvr_mgr.pr.c remote_profile; gna_profile_mgr.pr.c]`

## 8. `gna_profile_mgr`

Created per profile instance with the shared memory of 7.5. `[F: applications/gna_profile_mgr.pr.c]`

### 8.1 State table

| State | Forced? | Purpose |
|---|---|---|
| `init` | forced (initial) | compute scaling, death time, schedule first application starts |
| `idle` | unforced | exit: interpret the interrupt code as a key into the application-record table and read its action |
| `spawn` | forced | create and invoke application manager(s) for one application row |
| `close` | forced | an application instance ended: schedule its next repetition or the next row |
| `end` | forced | profile over: notify `gna_clsvr_mgr`, abort active custom apps, destroy self |

| From | To | Condition |
|---|---|---|
| init | idle | default |
| idle | spawn | self interrupt whose record action is "spawn" |
| idle | end | self interrupt whose record action is "profile end" |
| idle | close | self or process interrupt whose record action is "close" |
| spawn/close/end | idle | default |

Action codes: spawn -4, close -3, profile end -2, other -1. Operation modes: Serial (Random) 0,
Serial (Ordered) 1, Simultaneous 2. Repetition pattern: Serial 0, Concurrent 1. `[F: include/gna_mgr.h]`

### 8.2 Init

1. Traffic scaling factor f (6.4): `n_int = floor(f)`, `frac = f - n_int`; if `frac > 0` then
   `n_int += 1` and the first spawned instance gets scaling factor `frac`, the others 1.0; if `frac == 0`
   all instances get 1.0. Each spawn creates `n_int` manager processes. Remotely invoked profiles use 1.
2. Death time: if not remotely invoked: profile duration -100 means "End of Last Application"
   (`profile_ends_with_apps`; death time = simulation duration), else death = now + profile duration.
   Remotely invoked: death = now + 1e-4. A self interrupt is scheduled at death with the "profile end"
   record key.
3. Application starts by operation mode: Serial (Random): build the list of unstarted rows, pick one
   uniformly (`op_dist_uniform(n)` truncated), schedule it; Serial (Ordered): schedule row 0;
   Simultaneous: schedule every row. Remotely invoked: schedule only the designated custom row.

First start of a row: repetitions left = outcome(`Number of Repetitions`) + 1 - 1 (i.e. the record
stores `outcome` remaining after this one; absent distribution = infinite); offset = outcome(`Start
Time Offset`) (absent = `Never` -> death + 1 -> never, no log); remote invocation -> offset 0. If
`now + offset <= death` schedule a self interrupt with the record key; if it equals the death time the
end interrupt is cancelled and re-scheduled so it is processed after the application event (OPNET
processes same-time events in scheduling order). Otherwise log "application never starts" unless offset
was `Never`. `[F: gna_profile_mgr.pr.c app_first_start_schedule]`

### 8.3 Spawn

For the row's application type create `n_int` managers: database -> `gna_database_mgr`, email ->
`gna_email_mgr`, ftp -> `gna_ftp_mgr`, http -> `gna_http_mgr`, remote login -> `gna_rlogin_mgr`, print
-> `gna_print_mgr`, video -> `gna_video_calling_mgr`, voice -> `gna_voice_calling_mgr`, custom ->
`gna_custom_app_mgr` (the custom instance counter statistic is incremented by `n_int`). Application
duration: if the row's `Duration` distribution is present: outcome d; if d != -1000 and `now + d > death`
clip to `death - now`; if d == -1000 ("End of Last Task") standard applications use `death - now` while
custom applications are not given an end interrupt (they report completion themselves); absent
distribution (`End of Profile`) -> `death - now`. A close self interrupt is scheduled at `now + duration`
(same end-interrupt reordering as above). The manager is invoked with the row's `GnaT_Nam_Appl` whose
`application_duration` and `scaling_factor` are set (remote: duration = given profile duration).
Concurrent repetition: if repetitions remain, the next spawn is scheduled now at `now + outcome(Inter-
repetition Time)` (if <= death); the latest scheduled end among instances is remembered so the row is
considered finished only when its last instance closes. `[F: gna_profile_mgr.pr.c spawn state]`

### 8.4 Close

Serial repetition: if repetitions remain schedule the next spawn at `now + outcome(Inter-repetition
Time)` (if <= death), else move to the next row: Serial (Ordered) -> row+1 if any; Serial (Random) ->
another unstarted row chosen uniformly; Simultaneous -> nothing. Concurrent: only when the closing
instance is the row's last instance proceed to the next row. The application record is removed (custom
"End of Last Task" rows wait for all `n_int` instances). If the profile ends with its applications and
only the end record remains, the end interrupt is cancelled and re-scheduled at the current time.
`[F: gna_profile_mgr.pr.c close state, close_profile_check]`

### 8.5 End

Process interrupt to `gna_clsvr_mgr` with code offset + profile index (at the current time), free
tables, abort still-active custom applications (with a log), destroy the process. Managers of standard
applications are not killed here: they received their own duration and end themselves. `[F: gna_profile_mgr.pr.c end state]`

## 9. Standard applications

Common client behaviour (all `gna_*_cli` and single-process managers) `[F: gna_ftp_cli.pr.c, gna_email_cli.pr.c, gna_print_cli.pr.c, gna_database_mgr.pr.c, gna_rlogin_mgr.pr.c]`:
- Open an active TPAL session (6.4) at creation; `pk_send_time` / `conn_init_time` = that instant.
- Session established = remote interrupt `TPALC_EV_CONF_OPEN` or `TPALC_EV_IND_OPEN`; abort/close before
  establishment = `TPALC_EV_IND_ABORT`/`IND_CLOSE`/`CONF_CLOSE` -> "open failed" log and destroy.
- Received packets are reassembled; a packet with `command` = CLOSE_CONFIRM triggers (once) a remote
  interrupt `TPALC_CMD_CLOSE` to the `tpal` module; the session is finished when TPAL indicates
  `TPALC_EV_IND_CLOSE`; FTP/Email write their response time only on `IND_CLOSE` (not on abort).
- Statistics are dimensioned by "profile name / application name" annotation and registered only while
  the per-type statistic index is below the type's dimension limit (`GNAC_<T>_STAT_DIM`: FTP 100,
  Email 32, Print 32, Database 32, Remote Login 32, calling Voice 32, calling Video 32); HTTP has no
  such limit (no `GNAC_HTTP_STAT_DIM` exists and `gna_http_mgr` registers its dimensioned statistics
  unconditionally) `[F: gna_*_cli.pr.c / gna_*_mgr.pr.c defines; gna_http_mgr.pr.c]` `[corrected]`;
  global statistics are always written.

### 9.1 FTP

Manager (`gna_ftp_mgr`: states `init` F, `idle` U, `get/put` F, `end` F; idle -> get/put on self code -1,
idle -> end on self code -2) `[F: gna_ftp_mgr.pr.c]`:
- init: schedule the first client spawn at the current time and the end at `now + application
  duration`; load the inter-request distribution scaled by `1/scaling_factor`.
- get/put: create a `gna_ftp_cli`; `u = U(0,1)`; `u >= Command Mix` -> PUT else GET (Command Mix is the
  Get fraction: `50%` = 0.5); `request_size = ceil(positive outcome(File Size))` bytes; server =
  weighted choice; invoke the client; next spawn at `now + positive outcome(Inter-Request Time)` if `<=
  end` (end-interrupt reordering on equality). Inter-request time is measured from spawn to spawn.
- end: free and destroy (running clients continue to completion).

Client (`gna_ftp_cli`: `open` U -> `send` U on ESTAB, -> `close` U on abort/closed; send -> close on
CLOSED; close has no outgoing transition and destroys the process) `[F: gna_ftp_cli.pr.c]`:
- Session: service = application name, port 20, protocol from `Ftp Transport`.
- On ESTAB: GET -> request of `FTP_GET_REQUEST_SIZE` = 512 bytes with response count 1, response size =
  file size, command CLOSE. PUT -> request = file size bytes, response count 1, response size
  `FTP_PUT_RESPONSE_SIZE` = 512, command CLOSE; `Upload File Size (bytes)` = file size.
- Each received data packet (GET): `Download File Size (bytes)` = the bytes of the complete
  (reassembled) packet, i.e. the file size, once per transfer - not once per segment
  `[F: gna_ftp_cli.pr.c: received_traffic_stats_write runs only when the reassembly buffer
  completed a packet]` `[corrected]`.
- On TPAL `IND_CLOSE`: `Download Response Time (sec)` (GET) or `Upload Response Time (sec)` (PUT) =
  now - time the session open was requested (includes transport connection set-up and tear-down).
- Statistics (`Client Ftp`, dimensioned): `Traffic Sent (bytes/sec)`, `Traffic Sent (packets/sec)`,
  `Traffic Received (bytes/sec)`, `Traffic Received (packets/sec)`, `Download File Size (bytes)`,
  `Download Response Time (sec)`, `Upload File Size (bytes)`, `Upload Response Time (sec)`; global
  `Ftp.Traffic Sent/Received (bytes/sec|packets/sec)`, `Ftp.Download Response Time (sec)`,
  `Ftp.Upload Response Time (sec)`.

### 9.2 Email

Manager (`gna_email_mgr`: `init` F, `idle` U, `send` F, `end` F, `receive` F; codes -1 send, -2
receive, -3 end) `[F: gna_email_mgr.pr.c]`:
- init: schedule SEND at now; schedule RECEIVE at now unless the receive interarrival string is
  `constant (100000000000000)` (the `None` symbol); end at `now + duration`; both interarrival
  distributions scaled.
- send: client with type Email Send, server by weight, `email_count = nonnegative outcome(Send Group
  Size)`; invoke only if count != 0; next SEND at `now + positive outcome(Send Interarrival Time)` if <= end.
- receive: client with type Email Receive, `email_count = nonnegative outcome(Receive Group Size)`
  (invoked even when 0); next at `now + positive outcome(Receive Interarrival Time)`.

Client (`gna_email_cli`: `open` U -> `send` U (ESTAB) / `closed` F (abort); send -> closed on CLOSED)
`[F: gna_email_cli.pr.c]`:
- Session: service = application name, port 25, protocol from `Email Transport`.
- Send group of n emails: first n-1 packets each of `ceil(positive outcome(E-Mail Size))` bytes with
  response count 0 and response size 1 byte; the last packet has response count 1, response size
  `EMAIL_RESP_SIZE` = 16 bytes and command CLOSE.
- Receive group: one request of `EMAIL_REQ_SIZE` = 16 bytes, response count n, `list of sizes` = n
  outcomes of E-Mail Size (bytes), command CLOSE. The server returns n responses of those sizes.
- On `IND_CLOSE`: `Upload Response Time (sec)` (send) or `Download Response Time (sec)` (receive) = now -
  open request time.
- Statistics (`Client Email`): Traffic Sent/Received x2, `Download Response Time (sec)`, `Upload
  Response Time (sec)`; global `Email.*` same six.

### 9.3 Print

Manager (`gna_print_mgr`: `init` F, `idle` U, `send file to printer` F, `end` F; codes -1/-2):
first spawn at now; `file_size = ceil(positive outcome(File Size))`; next at `now + positive
outcome(Print Interarrival Time)` (scaled) if <= end. Client (`gna_print_cli`: `open` U -> `close` U
(ESTAB) / `closed` U; close -> closed on CLOSED): service = application name, port 102; on ESTAB
`File Size (bytes)` = file size; one packet of file size bytes, response count 0, response size
`PRINTER_ACK` = 512 (unused since count is 0), command CLOSE; the server answers CLOSE_CONFIRM only.
Statistics (`Client Print`): `Traffic Sent (bytes/sec)`, `Traffic Sent (packets/sec)`, `File Size
(bytes)`; global `Print.Traffic Sent (bytes/sec|packets/sec)`. No response time statistic.
`[F: gna_print_mgr.pr.c, gna_print_cli.pr.c]`

### 9.4 Database

Single process `gna_database_mgr` (`open` U initial, `idle` U, `entry/query` F, `get response` F,
`close session` U (terminal), `send close` F) `[F: gna_database_mgr.pr.c]`:

| From | To | Condition |
|---|---|---|
| open | idle | ESTAB |
| open | close session | abort or close indication |
| open | send close | self interrupt code -101 (application end) |
| idle | get response | stream interrupt |
| idle | close session | remote `IND_CLOSE`/`IND_ABORT`/`CONF_CLOSE` |
| idle | send close | self code -101 |
| idle | entry/query | self code -100 |
| idle | idle | default |
| entry/query, get response, send close | idle | default |

- open: session to the weighted server, service = application name, port 101, protocol `Database
  Transport`, ToS from the definition; on success death = now + duration, self interrupt -101 at death;
  transaction interarrival distribution scaled; statistics registered (`Client DB`, `Client DB Entry`,
  `Client DB Query`). On ESTAB: first transaction scheduled at the current time.
- entry/query: `u = U(0,1)`; `u >= Transaction Mix` -> Entry: request = `ceil(positive
  outcome(Transaction Size))` bytes, response 512 bytes, count 1, `type_of_request` = -2, and `Client DB
  Entry.Transaction Size (bytes)` written on send; else Query: request 512 bytes, response = transaction
  size, count 1, `type_of_request` = -3 (so Transaction Mix is the query fraction: `100%` = all queries).
  Next transaction at `now + positive outcome(Transaction Interarrival Time)` if <= death.
- get response: per received non-close-confirm packet: traffic statistics, `Response Time (sec)` for the
  matching type = now - stamp time of the request (the server copies the request), `Client DB
  Query.Transaction Size (bytes)` = received bytes for queries; CLOSE_CONFIRM -> TPAL close.
- send close: 1-byte packet, response count 0, command CLOSE.
- Statistics: `Client DB`: Traffic Sent/Received (bytes/sec, packets/sec); `Client DB Entry` and
  `Client DB Query`: Traffic Sent/Received x2, `Response Time (sec)`, `Transaction Size (bytes)`;
  global `DB Entry.*`, `DB Query.*`: Traffic Sent/Received x2 and `Response Time (sec)`.

### 9.5 Remote Login

Single process `gna_rlogin_mgr` with the same shape as the database manager (`idle`, `send command` F,
`open` U initial, `get response` F, `close session` U, `send close` F; codes -100 next command, -101
close) `[F: gna_rlogin_mgr.pr.c]`:
- open: port 23, protocol `Remote Login Transport`; death = now + duration; inter-command distribution
  scaled. On ESTAB the first command is scheduled at the current simulation time `[F: gna_rlogin_mgr.pr.c open exit]`.
- send command: `size = ceil(positive outcome(Terminal Traffic))`, `resp = ceil(positive outcome(Host
  Traffic))`; packet of `size` bytes with `echo required` = 1, response count 1, response size = size,
  `list of sizes` = [resp]; so the server sends back an echo of the command size followed by one response
  of `resp` bytes. Next command at `now + positive outcome(Inter-Command Time)` if <= death.
- get response: every received non-confirm packet writes `Response Time (sec)` = now - request stamp
  time (so both the echo and the host response produce a sample).
- Statistics (`Client Remote Login`): Traffic Sent/Received x2, `Response Time (sec)`; global `Remote
  Login.*` same.

### 9.6 HTTP

Manager `gna_http_mgr` (`init` F, `wait` U, `first_page` F, `inline` F, `objects retrieved` F, `client
closed` F, `close manager` F) `[F: gna_http_mgr.pr.c]`:

| From | To | Condition |
|---|---|---|
| wait | first_page | self interrupt code -4 (open page) |
| wait | inline | process interrupt code -5 from a client (header page received) |
| wait | objects retrieved | process interrupt code -6 (client finished its batch) |
| wait | client closed | process interrupt code -7 |
| wait | close manager | self interrupt code -3 (application end) |
| wait | wait | default; forced states return to wait |

Init: parse the page description (servers per object row from `Destination Preferences`, or all TPAL
services with that application name weighted by popularity when none are configured); page interarrival
distribution scaled; schedule the first page now; `http_version`, `max_pipelined_requests`; statistics
`Client Http.Page Response Time (seconds)`, `Downloaded Pages`, `User Cancelled Connections`; global
`HTTP.Page Response Time (seconds)`. End self interrupt at now + duration. Missing destination -> log and
no pages.

first_page: pick the header server: if the previous first page selected a server with repeats left,
reuse it (decrement); else weighted pick, then with probability `Initial Repeat Probability` set that
server's repeats left to `outcome(Pages Per Server)`, otherwise 0. If a page download is still in
progress: `User Cancelled Connections` += 1 and all open connections are aborted (page abandoned). HTTP
1.1: command GET, reuse an open non-closing connection to that server (cancelling its idle expiry) or
spawn one; HTTP 1.0: new connection, command GET+CLOSE. Header object size = nonnegative outcome of row
0's `Object Size`; row 0 count is always 1. `page_start_time` = now. Next page at `now + positive
outcome(Page Interarrival Time)` (interarrival measured from page start to page start).

inline: if the page has only row 0 the page is over. HTTP 1.1: for each row i >= 1, pick a server
(weighted among that row's servers), `k = nonnegative outcome(Number of Objects)`, each object's size =
nonnegative outcome(Object Size); group objects by server; per server reuse/spawn one session with
command RTRV and the list of objects; if `Number of Pipelined Requests` N > 0 and the list is longer
than N, only N are requested and the rest are queued on the session and sent in batches as each batch
completes. N <= 0 means every object of the page in one batch `[corrected]`: the attribute's symbol
`All Inlined Objects in a Page` is -1, and a literal `0` must be read the same way (a limit of 0 would
request nothing at all, so the page would never complete and every page interarrival would count as a
user cancellation). HTTP 1.0: for each object a new connection with command RTRV+CLOSE; at most `Max Connections`
(default 4) simultaneous sessions per server, excess objects queue and start when a session closes.

objects retrieved: HTTP 1.0 counts objects; HTTP 1.1 sends the next queued batch or declares the page
over. Page over: `Page Response Time (seconds)` = now - page start, `Downloaded Pages` += 1, and for
HTTP 1.1 the connection(s) get an expiry = `now + outcome(Max Idle Period)` after which the manager
tells the client to close (abort interrupt to the client process).

Client `gna_http_cli` (`init` F -> `open` U; open -> wait on ESTAB, -> closed on abort from TPAL, ->
close on application end; wait -> close on END_SESSION (abort/close request), -> closed on CLOSED; close
-> closed on CLOSED) `[F: gna_http_cli.pr.c]`:
- Opens a `tpal_req` session itself (flags ACTIVE, Local Port unspecified, Remote Port 80, Service =
  application name, Protocol from `Http Transport`).
- Send: one `gna` request per object in the batch: size = positive outcome(`Request Size`) bytes (or a
  cache-provided explicit size; 1 byte for a pure CLOSE), `response count` 1, `response size` = object
  bytes x 8, `http obj name` = `Object Group Name` unless "Not Used For Stats", `service type` HTTP,
  `command` CLOSE for GET+CLOSE / RTRV+CLOSE / CLOSE commands, `dest server name`, `http command`,
  custom back-end name/hit rate, application name; segmented at Segment Size.
- Receive: per response: traffic statistics and `Object Response Time (seconds)` = now - request stamp
  time (dimensioned statistic keyed by "profile / app [group]", created on first use, plus global
  `HTTP.Object Response Time (seconds)` and `Downloaded Objects`). When the number of received responses
  equals the batch size: notify the manager (code -5 after a GET, -6 after RTRV, with ICI
  `gna_http_sess_info` {`server_index`, `session_key`, `http_command`, `pkt_id`}). CLOSE_CONFIRM packets
  are ignored (TCP close is driven by the manager / the CLOSE command).
- Statistics (`Client Http`): `Traffic Sent (bytes/sec|packets/sec)`, `Traffic Received (bytes/sec|
  packets/sec)`, `Object Response Time (seconds)`, `Downloaded Objects`, plus the manager's three; global
  `HTTP.Traffic Sent/Received (bytes/sec|packets/sec)`, `HTTP.Object Response Time (seconds)`,
  `HTTP.Page Response Time (seconds)`.

Constants: `Http_Get_Size` 350 is defined in `gna_mgr.h` but referenced nowhere in the application
code; the request size always comes from the `Request Size` attribute (default `constant (350)`)
`[corrected]`. Commands GET 0, RTRV 1, WAIT 2, GET_WAIT 3,
CLOSE 4, GET_CLOSE 5, RTRV_CLOSE 6; signal modes NO_SIGNAL 0, SIGNAL 1, SIGNAL_CACHE 2; connection
NEW 0 / REUSE 1; versions HTTP10 0 / HTTP11 1. `[F: include/gna_mgr.h]`

## 10. Voice and Video Conferencing

### 10.1 Voice calling party (`gna_voice_calling_mgr`)

States `[F: gna_voice_calling_mgr.pr.c]`: `init` F (initial), `setup` U, `open` U, `connect` F,
`idle` U, `send` F, `receive` F, `close` F, `release` U, `wait` U, `end` U (terminal).

| From | To | Condition |
|---|---|---|
| init | setup | a signalling protocol (SIP or H.323) is configured |
| init | open | no signalling and the destination resolved |
| init | end | destination not resolvable (log) |
| setup | open | call setup succeeded and traffic plane simulated |
| setup | wait | call setup succeeded, control plane only (end interrupt scheduled at application end) |
| setup | end | call setup failed |
| open | connect | RTP session established (`RTPC_SESSION_ESTAB`) |
| open | release | abort or close indication |
| connect | idle | default |
| idle | send | self interrupt code -100 |
| idle | close | self interrupt code -101 |
| idle | release | `RTPC_SESSION_CLOSED` |
| idle | receive | `RTPC_PACKET_RECEIVED` |
| idle | idle | default |
| send/receive/close | idle | default |
| wait | release | self code -101 |
| release | end | default |

Parameters at `open` (from the application definition and the `"Voice Encoder Schemes"` registry, by
the outgoing encoder scheme name; unknown scheme -> log and defaults frame 0.004 s, lookahead 0, DSP
ratio 1, rates 64000 bps):
- `dsp_time = DSP Processing Ratio x Frame Size`; constraints: `Lookahead Size <= dsp_time`,
  `dsp_time >= Frame Size` (else simulation abort).
- `packet interarrival = dsp_time x Voice Frames per Packet / scaling_factor`.
- `speech packet size (bytes) = Frame Size x Coding Rate x Voice Frames per Packet / 8`.
- `first packet delay = dsp_time + Lookahead Size + Frame Size`.
- silence suppression = (silence coding rate == 0, i.e. `Speech Activity Detection` enabled).

Connect: first packet at `now + first packet delay` if before the application end (else close at
once); `speech_state` = false. Called-party attributes are carried in the `voice attributes` field of
every packet: incoming silence/talk-spurt distributions and strings, incoming encoder and MOS
environment, frames per packet, ToS, caller duration, scaling factor, calling node, application and
profile names, compression and decompression delays, simulation mode. `[F: gna_voice_calling_mgr.pr.c prepare_attributes]`

Send (`[F: send state]`): create a `gna` packet of the speech packet size, send through RTP
(`rtp_pk_send`), then: if `speech_state` is false -> set true, `end_of_speech = now + outcome(Outgoing
Talk Spurt Length)`, next = packet interarrival. If true: when `now > end_of_speech` and silence
suppression is on -> `speech_state` = false, next = outcome(Outgoing Silence Length), and a new RTP
stream is started; otherwise next = packet interarrival (without silence suppression the stream never
pauses; silence is sent at the speech packet size). Background-traffic mix: `next = next / (1 -
pct/100)` for pct < 100, else no discrete packets at all. If `now + next >= end` schedule the close
(-101) at the end instead.

Receive statistics (`[F: received_traffic_stats_write]`): per packet, `e2e = (now - stamp time) +
2 x packet interarrival + Compression Delay + Decompression Delay` (the two interarrivals stand for
encoding and decoding delay); `Packet Delay Variation` = population variance of all e2e samples so far
(sum/count - mean^2, clamped to 0 for tiny negatives); `Jitter (sec)` = (now - previous arrival) -
(RTP timestamp - previous RTP timestamp), written from the second packet on. MOS bookkeeping (10.3) and
`MOS Value`, `MOS Dejitter Delay`, `MOS Dejitter Loss Rate`, `MOS Network Loss Rate` per packet.

Statistics: dimensioned group `Voice Calling Party` (annotation `" src->dest (profile/application)"`):
`Traffic Sent (bytes/sec)`, `Traffic Sent (packets/sec)`, `Traffic Received (bytes/sec)`, `Traffic
Received (packets/sec)`, `Packet End-to-End Delay (sec)`, `Packet Delay Variation`, `Jitter (sec)`;
node-level `Voice Application.*`: the same seven plus `MOS Value`, `MOS Dejitter Delay`, `MOS Dejitter
Loss Rate`, `MOS Network Loss Rate`; global `Voice.*`: Traffic x4, `Packet End-to-End Delay (sec)`,
`Packet Delay Variation`, `Jitter (sec)`, `MOS Value`. The called party registers the same with group
`Voice Called Party`. `[F: gna_voice_calling_mgr.pr.c stats_register; gna_voice_called_mgr.pr.c]`

Called party (`gna_voice_called_mgr`: `open` U initial, `connect` U, `idle` U, `send` F, `receive` F,
`closed` U): spawned passively on nodes that support the Voice service (one spare passive client is
re-spawned when a call connects); on the first packet it adopts the caller's attributes (incoming
parameters become its outgoing), answers, and runs the same talk-spurt/silence sender and the same
receive statistics. `[F: gna_voice_called_mgr.pr.c states; gna_clsvr_mgr.pr.c passive_voice_client_spawn]`

Transport: voice uses the RTP service (`rtp_api`) rather than a direct TPAL session; RTP runs over UDP
to remote port 104. RTP packet format `rtp` `[F: rtp/rtp.pk.m decoded]`: field `rtp_header` (structure,
**96 bits** = the 12-byte RFC 3550 fixed header), `app_pkt` (packet, inherited size = the `gna` voice
packet), `dest_prohndl_ptr` (structure, 0 bits, delivery pointer) and `app_id` (int, 0 bits, multicast
delivery). So on the wire a G.711 10-ms voice packet is 80 bytes + 12 RTP + 8 UDP + 20 IP = 120 bytes
before the MAC header. The RTP session/stream machinery (`rtp_session_mgr`, `rtp_session_cli`) is
specified with the RTP module, not here.

### 10.2 Video conferencing

Calling party `gna_video_calling_mgr` (`open` U initial, `connect` U, `idle` U, `send` F, `receive` F,
`send close` F, `end` U) `[F: gna_video_calling_mgr.pr.c]`:
- open: TPAL active session, service `"Video Conferencing"`, port 100, protocol `Video Conferencing
  Transport`, server by weight; outgoing frame interarrival distribution scaled (string `constant (No
  Stream)` is replaced by a constant equal to the application end -> no frames); on ESTAB send a SETUP
  packet carrying `video attributes` (incoming frame interarrival string, incoming frame size
  distribution, caller duration, ToS, names, scaling). The SETUP packet is built directly (not through
  `app_pkt_create`): `op_pk_create_fmt ("gna")`, total size set to **64 bits** (8 bytes, no byte-to-bit
  conversion), `response count` 0, `response size` 64, `command` 201 `[F: tpal_app_support.ex.c
  app_video_setup_send]` `[corrected: was "64 bytes"]`.
- connect: on the CONNECT reply (built with `app_pkt_create (…, 64, 0, GNAC_CONNECT, …)`, i.e. 64 bytes
  = 512 bits, `command` 202, response count 0 `[F: gna_app_support.ex.c]`) start sending immediately.
- send: `interarrival = positive outcome(Outgoing Stream Interarrival Time)`; `size = ceil(nonnegative
  outcome(Outgoing Stream Frame Size))` bytes; packet with response count 0 through TPAL (segmented);
  next at `now + interarrival` (background mix adjustment); `>= end` -> CLOSE at end (1-byte CLOSE
  packet, then TPAL close on CLOSE_CONFIRM).
- receive: `e2e = now - stamp time`; `Packet Delay Variation` = running population variance.
- Statistics: `Video Calling Party` / `Video Called Party` (dimensioned "profile / app"): Traffic x4,
  `Packet End-to-End Delay (sec)`, `Packet Delay Variation`; node `Video Conferencing.*` and global
  `Video Conferencing.*` with the same six names.
- Called party (`gna_video_called_mgr`) mirrors the sender using the incoming parameters.

### 10.3 MOS model

`[F: applications/mos_support.ex.c; include/mos_support.h]`

Session initialisation reads the chosen `Voice Conversation Environments` row: `R0`, `Is`,
`Communication System` (-> advantage factor from `MOS Advantage Factors` table row `Value`), `Id`
{`D1`, `D2`, `D3`}, `Ie` row by codec family (row 0 for G.711, row 1 otherwise) {`G1`, `G2`, `G3`},
`Playout Delay` {`Mode` (fixed 0 / adaptive 1), `Nominal Value`, `Maximum Value`, `Minimum Value`,
`Sliding Mean Coefficient`, `Buffer Sizing Interval`}. Missing environment -> defaults.

Defaults: R0 94.77, Is 1.43, advantage 0, D1 0.024, D2 0.11, D3 177.3; Ie G.711: G1 0, G2 30, G3 15;
other codecs (G.729 family): G1 11, G2 40, G3 10; playout coefficient 0.2 (attribute default 0.5),
mode fixed, nominal 200 ms, maximum 250 ms, minimum 40 ms (Low 10 / Default 40 / High 80), sizing
interval -1 (`Between Talkspurts`). Packetisation delay per frame: G.711 4 ms; G.729 10 ms variable +
5 ms fixed; G.723 30 ms variable + 7.5 ms fixed (codec family from the encoder name prefix `G.711`,
`G.729`, `G.723`; anything else is treated as G.711).

The playout attributes are **milliseconds**, not seconds (`PLAYOUT_NOMINAL_DEFAULT` 200,
`MAXIMUM` 250, `MINIMUM` 40, Low 10 / High 80) `[F: include/mos_support.h]` `[corrected]`.

Per received packet (`delay` = the e2e above, in seconds): packet loss ratio = (network lost + dejitter
lost)/total, delay' = delay + packetisation delay (variable + fixed) x frames per packet + dejitter
buffer size x mean interarrival + compression + decompression; `d = 1000 x delay'` ms;
`Id = D1 d + D2 (d - D3) H(d - D3)`; `Ie = G1 + G2 ln(1 + G3 x loss)`; `R = R0 - Is - Id - Ie +
advantage`; MOS = 1 if R <= 0, 4.5 if R >= 100, else `1 + 0.035 R + 7e-6 R (R - 60)(100 - R)`.
Dejitter buffer sizing (adaptive mode, between talk spurts or every sizing interval): exponentially
weighted update of interarrival mean/variance, average delay and loss with the coefficient; then a
bisection between min and max buffer sizes (in packets = playout ms / (packetisation delay x frames x
1000)) maximising R where the loss model is `variance / ((b-1) x mean)^2 + average loss`. Fixed mode:
buffer = ceil(nominal / (variable packetisation delay x frames x 1000)), with the nominal value in
milliseconds. `mean interarrival` is **not** a measured interarrival: the session initialises it to
`variable packetisation delay x frames per packet` (`mos_hndl->inter_mean`), and only the adaptive
mode's sliding mean changes it. In fixed mode the dejitter term of the delay is therefore
`ceil(nominal / (pktdly_var x frames x 1000)) x pktdly_var x frames`, i.e. the nominal playout delay
rounded up to a whole packet - which is what acceptance test 28 expects (200 ms for G.711 with one
frame per packet). `[F: mos_support.ex.c mos_compute_dejitter_buffer_size, mos_session init]`
`[corrected]` Loss accounting in the receiver: a sequence
gap of k counts k-1 lost and k total; a late (reordered) packet beyond the buffer counts as a dejitter
loss; an in-order packet whose interarrival exceeds the dejitter delay counts as a dejitter loss. The
quantity compared with the dejitter delay is the difference of the two **arrival instants**, not of the
two end-to-end delays `[corrected]`: a delay difference is the measured interarrival minus the sender's
packet interval, and its sign flips when the delay drops while the real gap is long.
`[F: gna_voice_calling_mgr.pr.c received_traffic_stats_write]`

## 11. Custom Application (manager level)

`gna_custom_app_mgr` (`init` F, `wait` U, `nxt_task` F, `timeout` F, `abort` F, `complete` F, `end` U)
`[F: gna_custom_app_mgr.pr.c]`:

| From | To | Condition |
|---|---|---|
| init | wait | default |
| wait | nxt_task | a task completed (manual task complete, or ACE final response / trace complete) |
| wait | abort | application abort (duration expired, code `GnaC_App_Abort`) |
| wait | timeout | task timeout |
| nxt_task | complete | completed tasks == number of used tasks |
| nxt_task | wait | default |
| timeout | nxt_task | timeout action "next task" |
| timeout | complete | timeout action "next application" |
| complete | end | application complete |
| complete | abort | not complete |
| abort | end | default |

Behaviour: tasks are started according to `Task Ordering`: Serial (Ordered) = the dependency graph of
`Start Phase After`-style task start points (previous task ends / any task in group ends / all tasks in
group end); Serial (Random) = a random permutation weighted by `Task Weight`, `Number Of Used Tasks`
tasks executed; Concurrent = all independent tasks started at once. An application duration other than
"End of Last Task" (-1000) schedules an abort at `now + duration`. Statistics: `Custom
Application.Application Response Time (seconds)` (dimensioned) and global `Custom Application.Application
Response Time (sec)`; task level `Task Response Time (seconds)`, phase level `Phase Response Time
(seconds)`, `Request Response Round Trip Time (seconds)`, `Request/Response Packet Network Delay
(seconds)`, `Request Processing Time (seconds)`, `Request/Response Size (bytes)` (from the `gna_sup_*`
support layer). `[F: gna_custom_app_mgr.pr.c gna_ca_*; Oms_Dim_Stat_Reg name grep]`

`gna_task_mgr` (`init` F, `wait` U, `nxt_phase` F, `end` U, `TO_action` F, `abort` F, `complete` F):
wait -> nxt_phase on phase complete, -> TO_action on phase timeout, -> abort on task abort; nxt_phase ->
complete when completed phases == total phases; TO_action -> nxt_phase (skip to next phase) or complete
(skip to next task); complete -> end if complete else abort. `[F: gna_task_mgr.pr.c]`
The phase dependencies are **per phase**, not a count `[corrected]`: a phase whose `Start Phase After`
is `Previous Phase` starts when its immediate predecessor is done, and the task completes when every
phase is done. A layout such as {0: Previous Phase, 1: Previous Phase, 2: Application Starts} starts 0
and 2 with the task, and phase 2 can finish first - using the number of finished phases as the index of
the next one would then start phase 1 while phase 0 is still running.

`gna_phase_cli` (`init` F, `wait` U, `complete?` F, `end` U): wait self-loops on response send,
response packet send, connection closed; wait -> complete? on packet received, processing complete,
request (packet) send, connection established; -> end on phase abort or peer complete; complete? -> end
when the `End Phase When` marker is met, else back to wait. `gna_conn_cli` manages one transport
connection (`init` -> `port_wait` if the port is busy, else `open`; `wait` handles open indication,
established, packet send/receive, FIN, close/abort; -> `end` on closed/aborted). Phase traffic is
defined by the Task Config attributes of section 12.3. Request/response pacing `[F: gna_phase_cli.pr.c
phase_start, req_sent, next_req_schedule, next_pk_schedule, pk_create]`:

1. Phase start: `init = nonnegative outcome(Initialization Time)`; `total_requests = ceil(positive
   outcome(Request Count))`, except that the literal string `constant (0)` means 0 requests. If the
   destination is `Not Applicable` or `total_requests` = 0 the phase is processing-only and completes
   after `init`; otherwise the first request is sent after `init` and `Request Generation Time
   (seconds)` = init is written.
2. A request is `Packets Per Request` packets; each packet is `ceil(positive outcome(Request Packet
   Size))` bytes x 8 bits (format `gna_sup_phase_packet`, all fields 0 bits); packets within a request
   are spaced by `nonnegative outcome(Interpacket Time)`. The request start time is stamped on the first
   packet; `Request Size (bytes)` = total bytes of the request is written when the last packet leaves.
3. After a request is fully sent: with pattern `REQ->REQ->....RESP->....` (Concurrent) the next request
   is scheduled at `now + nonnegative outcome(Interrequest Time)` immediately (and `Request Generation
   Time (seconds)` is written); with pattern `REQ->RESP->REQ->RESP....` (Serial) the next request is
   scheduled only once the full response to the current one has arrived. If it was the last request and
   `End Phase When` = `Final Request Leaves Source` the phase signals completion at once.
4. Destination side: on a complete request wait `nonnegative outcome(Request Processing Time)` (or a
   CPU job named `Server Job Name` if given), then send `Packets Per Response` packets of `Response
   Packet Size` bytes spaced by the dest->source `Interpacket Time`; `No Response` = 0 packets.
5. Completion markers: `Final Request Leaves Source`, `Final Request Arrives at Destination`, `Final
   Response Leaves Destination`, `Final Response Arrives at Source` (default).

Dimensioned phase statistics (group = phase name, annotation = "profile / application / task")
`[F: gna_phase_cli.pr.c Oms_Dim_Stat_Reg]`: `Request Generation Time (seconds)`, `Request Size (bytes)`,
`Response Size (bytes)`, `Request Packet Network Delay (seconds)`, `Response Packet Network Delay
(seconds)`, `Packet Network Delay (seconds)`, `Request Processing Time (seconds)`, `Request Response
Round Trip Time (seconds)`; task level `Task Response Time (seconds)`; application level `Custom
Application.Application Response Time (seconds)` (local, dimensioned) and `Custom Application.Application
Response Time (sec)` (global).

## 12. Configuration objects

Distribution attributes accept the `oms_dist` grammar: `constant (v)`, `exponential (mean)`, `normal
(mean, variance)`, `uniform (min, max)`, `uniform_int`, `lognormal`, `pareto (location, shape)`,
`poisson`, `gamma`, `erlang`, `weibull`, `triangular`, `bernoulli`, `binomial`, `chi_square`, `extreme`,
`fast_normal`, `geometric`, `laplace`, `logistic`, `power function`, `rayleigh`, and `scripted (file)`
(values read cyclically from a csv/gdf). `[F: simple_source.pr.m, application_config.pr.m attribute menus]`

### 12.1 Application Config (`gna_attrib_definer_adv.nd.m`, process `application_config`)

Node attributes: `Application Definitions` (default `None`; symbol `Default` = the 16 sample rows
below), `MOS Advantage Factors` (`Default`), `Voice Conversation Environments` (`All Environments`),
`Voice Encoder Schemes` (`All Schemes`). `[F: gna_attrib_definer_adv.nd.m strings]`

Each `Application Definitions` row: `Name`, `Description` with exactly one of `Custom`, `Database`,
`Email`, `Ftp`, `Http`, `Print`, `Remote Login`, `Video Conferencing`, `Voice` set (others `Off`).
`[F: application_config.pr.m strings]`

Sample rows (symbol `Default`):

| Name | Type | Parameters |
|---|---|---|
| Database Access (Heavy) | Database | Transaction Mix 50%, Interarrival exponential (12), Size constant (32768) |
| Database Access (Light) | Database | 50%, exponential (30), constant (16) |
| Email (Heavy) | Email | symbol `High Load` |
| Email (Light) | Email | symbol `Low Load` |
| File Transfer (Heavy) | Ftp | Command Mix 50%, Inter-Request exponential (360), File Size constant (50000) |
| File Transfer (Light) | Ftp | 50%, exponential (3600), constant (1000) |
| File Print (Heavy) | Print | symbol `Color Prints` |
| File Print (Light) | Print | symbol `Text File` |
| Telnet Session (Heavy) | Remote Login | Inter-Command normal (30, 5), Terminal normal (60, 144), Host normal (25, 25) |
| Telnet Session (Light) | Remote Login | symbol `Low Load` |
| Video Conferencing (Heavy) | Video | symbol `VCR Quality Video` |
| Video Conferencing (Light) | Video | symbol `Low Resolution Video` |
| Voice over IP Call (PCM Quality) | Voice | symbol `PCM Quality and Silence Suppressed` |
| Voice over IP Call (GSM Quality) | Voice | symbol `GSM Quality Speech` |
| Web Browsing (Heavy HTTP1.1) | Http | symbol `Heavy Browsing` |
| Web Browsing (Light HTTP1.1) | Http | symbol `Light Browsing` |

Per-type attribute tables (name, type, default, meaning) `[F: application_config.pr.m strings + decoded symbol values]`:

Database: `Transaction Mix` (percent of queries, default 100%, menu 0/25/50/75/100), `Transaction
Interarrival Time` (s, distribution, `None` default in the empty row), `Transaction Size` (bytes),
`Symbolic Server Name` (`Database Server`), `Type of Service` (`Best Effort (0)`), `RSVP Parameters`
(`None`: Status Disabled, Outbound/Inbound Flow Default), `Back-End Custom Application` (`Not Used`:
Custom Application Name, Execution Probability Always/75%/50%/25%/Never = 100/75/50/25/0). Load symbols:
Low = 100%, exponential (30), constant (16); Medium = 100%, exponential (12), constant (512); High =
100%, exponential (12), constant (32768).

Email: `Send Interarrival Time`, `Send Group Size` (constant (3)), `Receive Interarrival Time`,
`Receive Group Size` (constant (3)), `E-Mail Size` (bytes, exponential (1024)), `Symbolic Server Name`
(`Email Server`), ToS, RSVP, Back-End. Symbols: Low = exponential (3600) / exponential (3600) / constant
(500); Medium = exponential (720) / exponential (720) / constant (1000); High = exponential (360) /
exponential (360) / constant (2000).

Ftp: `Command Mix (Get/Total)` (default 100%), `Inter-Request Time`, `File Size` (bytes), `Symbolic Server
Name` (`FTP Server`), ToS, RSVP, Back-End. Symbols: Low = 50%, exponential (3600), constant (1000);
Medium = 50%, exponential (720), constant (5000); High = 50%, exponential (360), constant (50000).

Http: `HTTP Specification` `[corrected]` - each symbol row sets only the attributes listed, everything
else keeps the attribute default (Max Connections 4, Number of Pipelined Requests `All Inlined Objects
in a Page`, Request Size constant (350)): symbol `HTTP 1.1`: Max Connections 2, Max Idle Period constant
(10); symbol `HTTP 1.0`: Version 1.0, Max Idle Period None, Request Size constant (350);
`Microsoft Internet Explorer 5.0`: Max Connections 2, Pipelined 1; `Netscape Communicator 4.0`: Version
1.0, Pipelined 1 `[F: application_config.pr.m decoded symbol rows]`),
`Page Interarrival Time` (s), `Page Properties` rows {`Object Size` (bytes, default symbol `Medium
Image`; symbols `Small Image` = `uniform_int (10, 400)`, `Medium Image` = `uniform_int (500, 2000)`,
`Large Image` = `uniform_int (2000, 10000)` `[F: application_config.pr.m]`), `Number of Objects` (default
constant (5); symbol `Single Object` = constant (1); row 0 always 1), `Location` (`HTTP Server`),
`Back-End Custom Application`, `Object Group Name` (`Not Used`/`HTTP Object`)}, `Server Selection`
{`Initial Repeat Probability` `[corrected]` (symbols None 0.0, Search 0.3, Browse 0.6, Research 0.9;
the attribute's own default is the symbol `Browse`, i.e. 0.6), `Pages Per Server` (exponential (10))}, RSVP, ToS. Symbols: Light Browsing = 1.1, exponential (720), page rows
[constant (500)/constant (1)], [Small Image/**constant (5)** `[corrected 2026-12-18, finding P1:
this said constant (1). The symbol's row 1 overrides Object Size ONLY, so Number of Objects keeps
the attribute default constant (5) -- application_config.pr.m:@66486 and @78623]`]; Heavy
Browsing = 1.1, exponential (60), [constant (1000)/constant (1)]; Searching = exponential (10),
[constant (1000)/1], [**Medium Image** `[corrected 2026-12-18, finding P3: this said constant
(1000). Row 1 overrides Number of Objects ONLY, so Object Size keeps the default symbol Medium
Image = uniform_int (500, 2000) -- application_config.pr.m:@67807 and @78119]`/
constant (2)], repeat Search, pages exponential (2); Image Browsing = exponential (10), [constant
(1000)/1], [Large Image/constant (7)], repeat Research, pages exponential (20).

Print: `Print Interarrival Time`, `File Size` (bytes), `Symbolic Printer Name` (`Printer`), ToS.
Symbols: Text File = exponential (90), normal (3000, 90000); B/W Images = exponential (180), normal
(10000, 1000000); Color Prints = exponential (360), normal (30000, 9000000).

Remote Login: `Inter-Command Time`, `Terminal Traffic` (bytes per command), `Host Traffic` (bytes per
command), `Symbolic Server Name` (`Remote Login Server`), ToS, RSVP, Back-End. Symbols: Low = normal
(120, 10), normal (10, 4), normal (5, 2.778); Medium = normal (60, 5), normal (20, 16), normal (10,
11.111); High = normal (30, 5), normal (60, 144), normal (25, 25).

Video Conferencing: `Frame Interarrival Time Information` (symbols `10 frames/sec` = constant (0.1),
`15 frames/sec` = constant (0.0667), `30 frames/sec` = constant (0.0333) for both `Incoming Stream
Interarrival Time` and `Outgoing Stream Interarrival Time`; `None` = `constant (No Stream)`), `Frame
Size Information` (`128X120 pixels` = constant (17280) bytes both ways, `128X240 pixels` = constant
(34560), `352X240 pixels` = constant (253440)), `Symbolic Destination Name` (`Video Destination`), ToS,
RSVP, `Traffic Mix` (`All Discrete`, 25 %, 50 %, 75 %, `All Background` = 0/25/50/75/100 percent
background). Symbols: Low Resolution = 10 fps + 128X120; High Resolution = 15 fps + 128X240; VCR
Quality = 30 fps + 352X240.

Voice: `Silence Length` (symbol `default`: Incoming/Outgoing exponential (0.65)), `Talk Spurt Length`
(`default`: exponential (0.352)), `Symbolic Destination Name` (`Voice Destination`), `Encoder Scheme`
(symbol -> same incoming and outgoing scheme; default `G.711`), `Voice Frames per Packet` (default 1;
menu 1/2/3/7/10), `Type of Service` (default `Best Effort (0)`; only the four symbol rows
`PCM Quality Speech`, `PCM Quality and Silence Suppressed`, `Low Quality Speech` and
`Low Quality and Silence Suppressed` set `Interactive Voice (6)` - the GSM and IP Telephony rows do
not, so `Voice over IP Call (GSM Quality)` runs at Best Effort) `[corrected]`, RSVP, `Traffic Mix`,
`Signaling` (`None` / SIP / H.323), `Traffic Modeling` (`Control & Traffic Plane` / `Control Plane Only`),
`Compression Delay` (0.02 s), `Decompression Delay` (0.02 s), `Conversation Environment` (Incoming /
Outgoing, default `Land phone - Quiet room`). Symbols: PCM Quality Speech = G.711; PCM Quality and
Silence Suppressed = G.711 (silence); Low Quality Speech = G.723.1 5.3K (+ silence variant); IP
Telephony = G.729 A (+ silence); GSM Quality Speech = GSM FR, and the silence-suppressed GSM symbol is
spelled `GSM Qualtiy and Silence Suppressed` in the shipped model library - OPNET's own typo, which a
scenario reproducing the real attribute string carries, so both spellings must resolve to
`GSM FR (silence)` `[corrected]`.

Custom: `Task Description` rows {`Task Name`, `Task Weight` (10)}, `Task Ordering` (`Serial
(Ordered)`, `Serial (Random)` with `Number Of Used Tasks` default `Number of Specified Tasks`,
`Concurrent`), `Transport Protocol` (TCP/UDP/Direct Delivery/FC/X.25/AAL 2/AAL 5 -> strings tcp, udp,
ddp, fc_trans, x25, aal2, aal5), `Transport Port` (`Default` = 450), `Type of Service`, `Connection
Policy` (`Refresh After Application` / `Reuse Across Tasks`), RSVP, `ACE Task Interdependency`.

ToS menu (all types): Best Effort (0), Background (1), Standard (2), Excellent Effort (3), Streaming
Multimedia (4), Interactive Multimedia (5), Interactive Voice (6), Reserved (7), AF11..AF43, EF.

### 12.2 Profile Config (`gna_profile_config_adv.nd.m`, process `profile_config`)

Attribute `Profile Configuration` rows `[F: profile_config.pr.m strings]`:

| Attribute | Type | Default | Meaning |
|---|---|---|---|
| `Profile Name` | string | `Enter Profile Name...` | referenced by nodes' Supported Profiles |
| `Applications` | table | `None` | rows below |
| `Applications.Name` | string | `Enter Application Name...` | application definition name |
| `Applications.Start Time Offset` | dist (s) | `uniform (5,10)`; symbols `No Offset` = constant (0), `Never` | first start after profile start (Simultaneous) or inter-application gap (Serial) |
| `Applications.Duration` | dist (s) | `End of Profile`; symbol `End of Last Task` (-1000) | application instance duration |
| `Applications.Repeatability` | compound | `Unlimited` (symbol `Once at Start Time` = Number of Repetitions constant (0)) | `Inter-repetition Time` (exponential (300)), `Number of Repetitions` (`Unlimited`), `Repetition Pattern` (`Serial`/`Concurrent`) |
| `Operation Mode` | enum | `Serial (Ordered)` (`Serial (Random)`, `Simultaneous`) | how application rows start |
| `Start Time` | dist (s) | `uniform (100,110)` | profile start |
| `Duration` | dist (s) | `End of Simulation`; symbol `End of Last Application` (-100) | profile duration |
| `Repeatability` | compound | `Once at Start Time` | profile repetitions: `Inter-repetition Time`, `Number of Repetitions`, `Repetition Pattern` |

Sample profiles (symbol `Sample Profiles`): Engineer {Web Browsing (Light HTTP1.1), Email (Light),
Telnet Session (Light), File Transfer (Light)}, Researcher {Web Browsing (Heavy HTTP1.1), Email (Light)},
E-commerce Customer {Web Browsing (Heavy HTTP1.1)}, Sales Person {Database Access (Light), Email (Light),
Web Browsing (Light HTTP1.1), File Print (Light)}, Multimedia User {Voice over IP Call (PCM Quality),
Video Conferencing (Light)}; all Simultaneous, applications Unlimited, profile Once at Start Time.

### 12.3 Task Config (`gna_custom_task_config_adv.nd.m`, process `task_config`)

Attribute `Task Specification` rows {`Task Name`, `Manual Configuration` (phase rows) or `ACE Filename`,
`ACE Parameters`}. Phase row attributes `[F: task_config.pr.m strings]`:

| Attribute | Default | Notes |
|---|---|---|
| `Phase Name` | `Unset` | also the statistic group name |
| `Start Phase After` | `Application Starts` | or `Previous Phase` / comma list of phases |
| `Source` | `Unset` | `Originating Source`, `Previous Source`, `Previous Destination` or a symbolic name |
| `Destination` | `Not Applicable` | processing-only phase if Not Applicable |
| `Source->Dest Traffic` | table | `Initialization Time` constant (1), `Request Count` constant (1), `Interrequest Time` exponential (1.0), `Request Packet Size` constant (1024) bytes, `Packets Per Request` constant (1), `Interpacket Time` constant (0), `Server Job Name` Not Applicable |
| `Dest->Source Traffic` | table (`No Response` = size 0 / 0 packets) | `Request Processing Time` constant (0), `Response Packet Size` constant (1024), `Packets Per Response` constant (1), `Interpacket Time` exponential (1.0), `Server Job Name` |
| `REQ/RESP Pattern` | `REQ->RESP->REQ->RESP.... (Serial)` | or `REQ->REQ->....RESP->.... (Concurrent)` |
| `End Phase When` | `Final Response Arrives at Source` | `Final Request Leaves Source`, `Final Request Arrives at Destination`, `Final Response Leaves Destination` |
| `Timeout Properties` | `Not Used` | `Max Phase Duration`, `Timeout Action` (`Skip To Next Phase` / `Skip To Next Task`) |
| `Transport Connection` | `Default` | `Policy` (`As Specified per Connection` / `New Connection per Request`), `Connections` rows {`Tag` Default, `Transport Protocol` Default, `Transport Port` Default, `Policy` `Refresh After Phase`/`Reuse Across Phases`} |
| task-level `Connection Policy` | `Refresh After Task` | or `Reuse Across Tasks` |

Example tasks `ssl_handshake` and `ssl_client_authenticate` (4-byte single-packet phases alternating
server->client and client->server) ship as symbol `Example Tasks`.

## 13. Node-level application attributes (workstation/server)

| Attribute (node) | Module attribute | Default | Used by |
|---|---|---|---|
| `Application: ACE Tier Configuration` | - | `Unspecified` | ACE |
| `Application: Destination Preferences` | `application.Destination Preferences` | `None` | 7.4 |
| `Application: Multicasting Specification` | - | `None` | multicast group registration |
| `Application: RSVP Parameters` | `application.RSVP Application Parameters` | `None` | RSVP |
| `Application: Segment Size` | `application.Segment Size` | `64,000` bits (= 8,000 bytes) | 6.2 |
| `Application: Source Preferences` | `application.Source Preferences` | `None` | custom symbolic sources |
| `Application: Supported Profiles` | `application.Supported Profiles` | `None` | 7.4 |
| `Application: Supported Services` | `application.Services` | `None` | 7.3 |
| `Application: Transport Protocol Specification` | `application.Transport Protocol` | `Default` | 7.3 |
| `Client Address` / `Server Address` | `tpal.Address` | `Auto Assigned` | 5.1 |
| `CPU Resource Parameters` | `CPU.Resource Parameters` | Number of Resources 1, Task Contention Mode `Contention Already Modeled` | 7.6 |
| `CPU Background Utilization` | `CPU.background utilization` | `None` | CPU |
| `Server: Modeling Method` | `CPU.Compatibility Mode` | `Simple CPU` | server jobs |
| `Server: Advanced Server Configuration` | `CPU.Advanced Server Configuration` | `Sun Ultra 10 333MHz:: 1 CPU, 1 Core(s) Per CPU, 333MHz, Solaris, System` | detailed server mode |
| `LAN Supported Profiles` | `application.LAN Supported Profiles` | - | LAN nodes only |
| `Cache Hit Rate` (module, `%`) | - | `None` = -1.0 (disabled; any value >= 0 enables caching); menu 0% / 25% / 50% / 75% / 100% | web cache `[F: gna_clsvr_mgr.pr.m attribute table]` |

`[F: ethernet_wkstn_adv.nd.m / ethernet_server_adv.nd.m strings]`

## 14. Voice encoder table and MOS environments

`Voice Encoder Schemes` rows (symbol `All Schemes`) `[F: application_config.pr.m strings + decoded values]`.
Each row: `Codec Type`, `Name`, `Frame Size`, `Lookahead Size`, `DSP Processing Ratio` (1.0 unless
stated; menu 1.0/1.1/1.2/1.5/1.8/2.0), `Coding Rate`, `Speech Activity Detection` (the `(silence)`
variants have it Enabled, i.e. silence rate 0), `Equipment Impairment Factor (Ie)` (`unknown` = flow
analysis only), `Packet Loss Robustness Factor (Bpl)` (`default`; G.711 4.3, G.711 (silence) 25.1).

| Name | Codec | Frame | Lookahead | Rate |
|---|---|---|---|---|
| G.711, G.711 (silence), G.711 App.I, G.711 App.I (silence) | PCM | 10 ms | 0 | 64 kbps |
| G.729 A, G.729 A (silence) | CS-ACELP | 10 ms | 5 ms | 8 kbps |
| G.723.1 5.3K (+silence) | ACELP | 30 ms | 7.5 ms | 5.3 kbps |
| G.723.1 6.3K (+silence) | MP-MLQ | 30 ms | 7.5 ms | 6.3 kbps |
| GSM FR (+silence) | RPE-LTP | 20 ms | 0 | 13 kbps |
| GSM EFR (+silence) | ACELP | 20 ms | 0 | 12.2 kbps |
| GSM HR (+silence) | VSELP | 20 ms | 0 | 8 kbps (one row lists 13 kbps) |
| G.726 16K/24K/32K/40K (+silence) | ADPCM | 10 ms | 0 | 16/24/32/40 kbps |
| G.728 12.8K, G.728 16K (+silence) | LD-CELP | 10 ms | 0 | 12.8/16 kbps |
| IS-641 (+silence) | ACELP | 20 ms | 0 | 7.4 kbps |

Frame size menu: 4/10/20/30 ms; lookahead menu 0/2/5/7/7.5/10 ms.

Derived defaults for the sample `G.711`, 1 frame per packet: packet every 10 ms, 80 bytes of payload,
first packet 20 ms after connect (10 + 0 + 10 ms). With `Voice Frames per Packet` = 10: 100 ms, 800 bytes.

`Voice Conversation Environments` rows (`All Environments`) `[F: decoded application_config.pr.m]`:

| Name | Communication System | R0 | Is | Playout Delay |
|---|---|---|---|---|
| Land phone - Quiet room | Conventional Wirebound | 94.77 (attribute default) | 1.43 | default (fixed 200/250/40 ms) |
| Land phone - Noisy room | Conventional Wirebound | 90.74 | 5.67 | default |
| Cell phone in building | Cellular Mobility in a Building | 85.91 | 2.32 | Adaptive |
| Cell phone in SUV or sedan | Mobility across geographical area | 80.73 | 3.24 | Adaptive |
| Cell phone in convertible | Mobility across geographical area | 70.32 | 4.87 | Adaptive |

All rows: `Id` D1 0.024, D2 0.11, D3 177.3; `Ie` rows {row 0, labelled Codec `G.729`: 11/40/10; row 1,
labelled `Default`: 11/40/10} `[corrected]`. `mos_init` picks the row by codec family alone - row 0 for
the G.711 family, row 1 for every other codec - and never reads the row's `Codec` label, so a G.711 call
in any shipped environment uses G1 = 11, G2 = 40, G3 = 10 even though row 0 is labelled G.729. The
constants 0/30/15 (`MOS_DEFAULT_Ie_G711_*`) apply only when no Application Config node or no named
environment is found (`mos_default_init`); there is no G.711 `Ie` row anywhere in the shipped table. `MOS Advantage
Factors` rows (symbol `Default`, integer `Value`) `[F: application_config.pr.m hex-decoded]`:
`Conventional Wirebound` 0, `Cellular Mobility in a Building` 5, `Mobility across geographical area`
10, `Hard-to-reach locations` 20 (the ITU-T G.107 advantage-factor table). An environment whose
`Communication System` is not in the table gets advantage 0.

## 15. Traffic generators

### 15.1 `simple_source` (traf_gen)

Attributes `[F: traf_gen/simple_source.pr.m decoded]`:

| Attribute | Type | Default | Meaning |
|---|---|---|---|
| `Packet Interarrival Time` | dist string (s) | `constant (1.0)` | time between generations |
| `Packet Size` | dist string (bits) | `constant (1024)` | size; `None` symbol available |
| `Packet Format` | string | `NONE` | `NONE` = unformatted; unknown format -> warning and unformatted |
| `Start Time` | double (s) | 10.0 | `Infinity` (-1) disables |
| `Stop Time` | double (s) | `Infinity` | stop; a finite stop <= start disables with a warning |

States: `init` (unforced initial; a forced `init` would be left during the begsim interrupt and the
first packet would leave at t = 0 instead of at the start time) `[corrected]`, `generate` (unforced),
`stop` (unforced). Transitions: init -> generate
on START (self code 0 at start time), init -> stop on DISABLED (self code 2 scheduled at the current
time when start is infinite); generate -> generate on PACKET_GENERATE (code 1) with executive "generate
packet"; generate -> stop on STOP (code 2 at stop time); the init -> generate transition also executes
"generate packet". Init state enter, at the end of the enabled branch (after the START and STOP
interrupts were scheduled): draw the first interarrival and clamp a negative outcome to 0
`[corrected]`. Generate state enter: draw the next interarrival (negative outcomes clamped to 0),
schedule self code 1 at now + interarrival. Packet creation: `size = ceil(outcome(Packet Size))`;
unformatted `op_pk_create(size)` or formatted with total size set; statistics `Generator.Traffic Sent
(packets/sec)` (1 then 0), `Generator.Traffic Sent (bits/sec)` (size then 0), `Generator.Packet Size
(bits)` (size), `Generator.Packet Interarrival Time (secs)` (last drawn interarrival); send on stream 0.
Stop state: cancel the pending generation event. Note the first packet is sent at the start time itself
(the init -> generate transition executive), then packets follow at interarrival spacing. Because the
transition executive writes whatever `next_intarr_time` currently holds and `init` drew it, the first
`Packet Interarrival Time` sample is that first drawn value and the model consumes one draw more from
the interarrival distribution than it sends packets `[corrected]`.

### 15.2 `bursty_source` (traf_gen, used by `ethernet_station_adv`)

All four transition conditions test the interrupt **type** as well as the code
(`intrpt_type == OPC_INTRPT_SELF && intrpt_code == ...`) `[F: bursty_source.pr.m #define block]`, and
the model has no default transition: START is code 0, which is also the code of every stream interrupt,
so a condition on the code alone would take an arriving packet for a START.

Attribute `Traffic Generation Parameters` (symbol `Default`): `Start Time` constant (5.0) (`Never`
disables; node table shows 5.0), `ON State Time` exponential (10.0), `OFF State Time` exponential
(90.0), `Packet Generation Arguments` {`Interarrival Time` exponential (1.0) s, `Packet Size`
exponential (1024) bytes (station table: uniform (46, 1500)), `Segmentation Size` `No Segmentation` (-1)
bytes}, `Stop Time` `Never`. `[F: traf_gen/bursty_source.pr.m; ethernet_station_adv.nd.m]`

States `init` (unforced; the model leaves it on the START self interrupt, so the first OFF period
begins at the start time - acceptance test 31 puts the first packet at start + OFF = 95 s)
`[corrected]`, `off` (unforced), `on` (unforced). init: read attributes (start time drawn once
from its distribution); if start >= 0 schedule self code 0 at now + start. off enter: `off_period =
outcome(OFF)`; if `now + off < stop` schedule self code 10 (OFF_TO_ON). on enter: if the interrupt was
OFF_TO_ON: `on_period = positive outcome(ON)`, `off_state_start = now + on_period`, schedule self code
30 (ON_TO_OFF) at that time. Always: next arrival = now + positive outcome(interarrival); create one
packet of `floor(positive outcome(size)) x 8` bits (so at least one packet per ON period); write
`Traffic Source.Packet Generation Status` (1), `Traffic Source.Traffic Sent (bits)`, `(bits/sec)`
(value then 0), `(packets)`, `(packets/sec)` (1 then 0) both local and global; optional segmentation;
send on stream 0; if `next + 1e-12 < off_state_start` and `< stop` schedule self code 20 (ON_TO_ON).
Transitions: init -> off (default); off -> on on INACTIVE_TO_ACTIVE (code 10); on -> on on REMAIN_ACTIVE
(code 20); on -> off on ACTIVE_TO_INACTIVE (code 30). Initial state after start is OFF.

### 15.3 `ethernet_mac_interface`

Attributes `low dest address` / `high dest address` (node: `Lowest/Highest Destination Address`,
symbols `Minimum Dest Address` / `Maximum Dest Address` = -2, `Broadcast` = -1). Init registers in the
process registry (location `mac_if`), installs a `mac_request` ICI for the whole simulation, waits one
self interrupt for the MAC to register, then reads the MAC's address and auto-address handle and the
stream indices. Destination selection: both bounds at the symbols -> any address in the network; equal
bounds -> fixed address (or broadcast when -1; invalid address -> error); otherwise a random address in
the index range [low, high] of the global address table. Packets from the application layer: pick a
destination != own address (retry up to 1024 times), set `dest_addr` (int64) in the ICI and send to the
MAC; packets from the MAC are forwarded to the application layer (stream 0). Mixed Broadcast/non-
Broadcast bounds are an error; high < low resets both to the symbols with a warning. `[F: ethernet/ethernet_mac_interface.pr.m strings]`

### 15.4 `sink`

Discards every arriving packet and writes `Traffic Sink.Traffic Received (bits)`, `(bits/sec)`,
`(packets)`, `(packets/sec)` and `Traffic Sink.End-to-End Delay (seconds)` = now - packet creation
time, local and global. `[F: docs/opnet-study/02-process-models-and-kernel.md (sink.pr.c excerpt)]`

## 16. Master statistics table

Scope L = local (module), G = global, D = dimensioned (per profile/application annotation). "rate"
means written as value followed by 0.0 for sum/time capture.

| Group.Name | Scope | Written when |
|---|---|---|
| UDP.Traffic Sent (Packets/Sec), (Bytes/Sec) | L | per datagram sent (bytes incl. 8-byte header) |
| UDP.Traffic Received (Packets/Sec), (Bytes/Sec) | L | per datagram received |
| UDP.Number of Sessions over UDP | L (tpal) | on session open confirm and close |
| UDP.Session Send Rate (packets), (bytes), (packets/sec), (bytes/sec) | L (tpal) | per application packet sent |
| UDP.Session Receive Rate (packets), (bytes), (packets/sec), (bytes/sec) | L (tpal) | per packet delivered |
| UDP.Session Delay (sec) | L (tpal) | per packet delivered: TPAL-to-TPAL latency |
| Server Performance.Load (tasks/sec), Load (requests/sec), Task Processing Time (sec) | L | `Load (tasks/sec)`: gauge of open server sessions, written on every session open (+1) and close (-1); `Load (requests/sec)`: per request; `Task Processing Time`: per job completion |
| Server <T>.Traffic Received/Sent (bytes/sec, packets/sec), Load (sessions/sec), Load (requests/sec), Task Processing Time (sec) | L D | server side per application |
| <G>.Traffic Sent/Received (bytes/sec, packets/sec) for Remote Login, Email, Ftp, HTTP, Print (recv only), DB Entry, DB Query | G | server side |
| Cache.Hit Rate | L, G | web cache |
| Custom Application.Active Custom Application Instance Count | L | custom spawn/close |
| Client Ftp.* (8 names, 9.1); Ftp.* (6 names) | L D / G | FTP client |
| Client Email.* (6); Email.* (6) | L D / G | Email client |
| Client Print.Traffic Sent (bytes/sec, packets/sec), File Size (bytes); Print.Traffic Sent x2 | L D / G | Print client |
| Client DB.Traffic Sent/Received x2; Client DB Entry / Client DB Query.{Traffic x4, Response Time (sec), Transaction Size (bytes)}; DB Entry.* / DB Query.* {Traffic x4, Response Time (sec)} | L D / G | Database |
| Client Remote Login.{Traffic x4, Response Time (sec)}; Remote Login.* same | L D / G | Remote login |
| Client Http.{Traffic x4, Object Response Time (seconds), Downloaded Objects, Page Response Time (seconds), Downloaded Pages, User Cancelled Connections}; HTTP.{Traffic x4, Object Response Time (seconds), Page Response Time (seconds)} | L D / G | HTTP |
| Voice Calling Party / Voice Called Party.{Traffic x4, Packet End-to-End Delay (sec), Packet Delay Variation, Jitter (sec)}; Voice Application.{same 7 + MOS Value, MOS Dejitter Delay, MOS Dejitter Loss Rate, MOS Network Loss Rate}; Voice.{Traffic x4, Packet End-to-End Delay (sec), Packet Delay Variation, Jitter (sec), MOS Value} | L D / L / G | Voice |
| Video Calling Party / Video Called Party.{Traffic x4, Packet End-to-End Delay (sec), Packet Delay Variation}; Video Conferencing.{same 6} | L D / L+G | Video |
| Custom Application.Application Response Time (seconds)/(sec); task/phase statistics (section 11) | L D / G | Custom |
| Generator.Traffic Sent (bits/sec), (packets/sec), Packet Size (bits), Packet Interarrival Time (secs) | L | simple_source |
| Traffic Source.Packet Generation Status, Traffic Sent (bits), (bits/sec), (packets), (packets/sec) | L, G | bursty_source |
| Traffic Sink.Traffic Received (bits), (bits/sec), (packets), (packets/sec), End-to-End Delay (seconds) | L, G | sink |

Capture modes declared in the model files: `bucket/default total/sum_time` for rates,
`bucket/default total/sample mean` for sizes/delays, `bucket/default total/sum` for counts, `normal`
for status. `[F: simple_source.pr.m, bursty_source.pr.m, ethernet_station_adv.nd.m strings]`

## 17. Timers, constants and formulas (summary)

| Item | Value | Source |
|---|---|---|
| UDP ephemeral port start / sequence | 255 counter -> ports 256, 258, 260, ... (the port handed out is never itself tested) | rip_udp_v3.pr.c |
| TPAL ephemeral port start / sequence | 1024 counter -> ports 1025, 1026, 1027, ... `[corrected]` | tpal_intf_udp_v3.pr.c |
| UDP max payload | 524216 bits | udp_api.h |
| UDP header | 8 bytes (64-bit `fields`) | udp_dgram_v2.pk.m |
| gna header | 0 bits; min packet 8 bits | gna.pk.m, tpal_app_support.ex.c |
| RTP header (voice) | 96 bits | rtp/rtp.pk.m |
| Application Segment Size | 64,000 bits default (8,000 bytes); segments cut in bits | gna_clsvr_mgr.pr.m, tpal_app_support.ex.c |
| Server Overhead default | 1e-6 s/request (menu 1e-6, 1e-3) | gna_clsvr_mgr.pr.m |
| HTTP image symbols | Small uniform_int (10, 400), Medium uniform_int (500, 2000), Large uniform_int (2000, 10000) bytes | application_config.pr.m |
| MOS advantage factors | 0 / 5 / 10 / 20 | application_config.pr.m |
| CLOSE_CONFIRM packet | 64 bits, command 5 | gna_clsvr_mgr.pr.c |
| explicit CLOSE packet | 8 bits, command 2, count 0 | gna_*_mgr.pr.c |
| video SETUP | 64 **bits** (size set directly), command 201, response count 0, response size field 64 | tpal_app_support.ex.c app_video_setup_send |
| CONNECT (voice and video called party) | 64 bytes = 512 bits (via app_pkt_create), command 202, response count 0 | gna_app_support.ex.c |
| FTP get request / put response | 512 bytes | gna_ftp_cli.pr.c |
| Email request / last response | 16 bytes | gna_email_cli.pr.c |
| DB query request / entry response | 512 bytes | gna_database_mgr.pr.c |
| Printer ack | 512 bytes (unused, count 0) | gna_print_cli.pr.c |
| HTTP request size default | constant (350) bytes | application_config.pr.m |
| Server service time | overhead + size/(8 x speed), overhead ~ normal(o, o^2/100) | gna_clsvr_mgr.pr.c |
| Profile end code offset | 100000000 | gna_clsvr_mgr.pr.c |
| Max session id | 1073741823 | gna_clsvr_mgr.pr.c |
| Lower-layer init handshake | 6 self interrupts code -1 at t = 0, then -2, then -3 | gna_clsvr_mgr.pr.c |
| Remote profile duration | 1e-7 s (clsvr) / 1e-4 s (profile mgr) | both files |
| Repetition count | outcome + 1 (constant (0) = once) | gna_profile_mgr.pr.c, gna_clsvr_mgr.pr.c |
| Special duration constants | -100 End of Last Application, -1000 End of Last Task | gna_mgr.h |
| Email receive "None" | `constant (100000000000000)` | gna_email_mgr.pr.c |
| Voice packet interarrival | DSP ratio x frame size x frames per packet / scaling | gna_voice_calling_mgr.pr.c |
| Voice packet size | frame size x rate x frames / 8 bytes | same |
| Voice first packet | dsp_time + lookahead + frame size after connect | same |
| Voice e2e | network + 2 x interarrival + compression + decompression | same |
| Jitter | (arrival gap) - (RTP timestamp gap) | same |
| Delay variation | population variance of e2e samples | gna_support.ex.c |
| MOS | R = R0 - Is - Id - Ie + A; MOS = 1 + 0.035R + 7e-6 R(R-60)(100-R) clipped [1, 4.5] | mos_support.ex.c |
| Id, Ie | D1 d + D2 (d-D3)H(d-D3); G1 + G2 ln(1 + G3 p) | mos_support.ex.c |
| bursty_source precision guard | 1e-12 s | bursty_source.pr.m |
| ethernet_mac_interface retries | 1024 | ethernet_mac_interface.pr.m |

## 18. RFC comparison and known OPNET simplifications

UDP (RFC 768): the 8-byte header size is modelled; the checksum is never computed (field 0) and never
verified; no pseudo-header; a datagram to an unbound port is silently dropped (RFC 1122 wants ICMP Port
Unreachable); length is header + payload in bytes using integer division of bits (payloads that are not
whole bytes are truncated in the length field only); there is no socket close, no per-socket receive
buffer, no ICMP error reporting to the application; port assignment is deterministic and non-standard
(256, 258, ...). A payload above 65527 bytes is dropped rather than fragmented (IP fragmentation happens
below UDP for payloads within the limit).

TPAL/UDP "sessions" are an OPNET fiction: an active UDP open completes instantly without any packet
exchange; a passive session is created per server service and adopted by the first datagram; sessions
close on a CLOSE_CONFIRM application packet or explicit request, not on any UDP event.

Application layer: HTTP/FTP/Email/etc. are size/timing models, not protocol implementations: no
headers (0-bit fields), no HTTP status lines, no FTP control connection (one TCP connection per file,
GET request of 512 bytes, opened to port 20, which RFC 959 assigns to the FTP *data* connection; the
control port 21 is never used), no SMTP/POP dialogues (16-byte requests), no telnet option negotiation
(echo = same size as the command). Response times include transport connection set-up and tear-down
for FTP and Email (measured from the open request until TPAL's close indication), but are measured per
response packet for DB/Remote Login/HTTP objects (request stamp to response arrival). HTTP 1.1
pipelining and persistent connections are modelled by connection reuse and idle expiry only; TCP
behaviour comes entirely from the TCP model. Server CPU: a job's service time is proportional to the
response (download-type) or request (upload-type) size; "Simple CPU" with contention already modelled
processes jobs independently (no queueing). Voice: a two-state talk-spurt/silence source with packet
sizes derived from codec tables; the mouth-to-ear delay adds two packet intervals as codec delay; MOS is
the E-model (ITU-T G.107 simplified per Cole and Rosenbluth); jitter is a raw per-packet value, not the
RFC 3550 smoothed estimator; delay variation is a running population variance (not inter-packet). Video:
frames are single application packets (segmented at Segment Size, 64,000 bits by default) with no codec model.

## 19. Acceptance tests (our implementation must pass)

UDP
1. Bind sequence: three CREATE_PORT with port -1 on an empty UDP yield ports 256, 258, 260; a fourth with
   explicit port 258 returns status 2 (in use); explicit 5000 returns 1.
2. Encapsulation: a 1000-byte payload gives a datagram of 8064 bits; `fields.length` = 1008;
   `UDP.Traffic Sent (Bytes/Sec)` sample = 1008 followed by 0; a 1001-bit payload gives length 8+125 = 133.
3. Oversize: a payload of 524217 bits is dropped (no datagram, a log entry), 524216 bits is sent.
4. Demux: datagram to a bound port is delivered on the TCB's stream with ICI fields rem_addr/rem_port/
   local_port/Type of Service/interface received/incoming_intf_index set; datagram to an unbound port is
   destroyed and counted only in Traffic Received.
5. ICI multicast rule: remote port 520 + multicast destination sets multicast_major_port = strm_index
   and multicast_minor_port = local_minor_port; the same holds for 521, 1985 and 698 (OLSR); remote
   port 546 sets out_intf_index = strm_index regardless of the destination; any other port sets
   neither. `[corrected]` "Sets neither" means the SEND state does not *write* them - it does not mean
   the datagram carries no multicast ports: the `inet_encap_req` ICI is created once in `init` and
   reused for every send, so a port-520 unicast send that follows a port-520 multicast send still
   carries the multicast ports the earlier send left behind. The test asserts that behaviour, since it
   is what a 1:1 rebuild has to show.
6. Determinism: two runs with the same seed produce identical port assignments and statistic streams,
   for every partition and thread count - including a scenario in which one node registers a service
   and another opens a session for it at the *same* simulation time (5.8.5: the registration is
   visible one picosecond later, on every configuration).

TPAL
7. Service registry: a server with Supported Services = {Http app} registers service (name, protocol
   tcp, port 80, popularity) and opens exactly one passive session even when two HTTP applications are
   enabled; a client active open with that service name, host **and the registered port** resolves
   (the same open with an unspecified or different port is refused, 5.1); an unknown host yields
   Session ID NIL and the client process destroys itself after an "open failed" log.
8. UDP session: an active open returns CONF_OPEN at the same simulation time; the first datagram from
   the client to a passive server session produces IND_OPEN at the server, then data; the client's local
   port is **1025** for the first session and 1026 for the second (the counter is raised before it is
   tested, see 5.3 step 2). `[corrected]`
9. `UDP.Session Delay (sec)` equals the sum of the modelled UDP/IP/MAC/link delays between the two TPAL
   layers (verify analytically on a single 10 Mbps link: 8064-bit datagram + Ethernet overhead).

Profiles
10. Profile Start Time constant (100), Duration End of Simulation, one application with Start Time
    Offset constant (5): the application manager is created at t = 105; with Repeatability Once at
    Start Time there is exactly one profile instance.
11. Operation Mode Serial (Ordered), two applications with Duration constant (10) and Start Time Offset
    constant (5): second application starts at 100 + 5 + 10 + 5 = 120 (offset applied again after the
    first ends); Simultaneous: both start at 105.
12. Application Repeatability: Number of Repetitions constant (2), Inter-repetition Time constant (30),
    Pattern Serial, Duration constant (10): instances start at 105, 145, 185 (three runs = outcome + 1);
    Pattern Concurrent: 105, 135, 165.
13. Traffic Scaling Factor 2.5 (All Traffic): each spawn creates 3 managers; the first has
    interarrival means divided by 0.5 (i.e. multiplied by 2), the other two unscaled.
14. Profile Duration End of Last Application (-100): the profile ends at the moment the last
    application instance closes and the clsvr receives the end interrupt with code offset + index.

FTP / Email / Print / DB / Rlogin
15. FTP with Command Mix 100%, File Size constant (50000), Inter-Request constant (360): clients spawn
    at the application start and every 360 s; each sends a 512-byte request with response count 1 and
    response size 400000 bits; the server reply is 400000 bits segmented at the default Segment Size of
    64000 bits into 7 TPAL packets (6 x 64000 + 16000 bits; `Server Ftp.Traffic Sent (packets/sec)`
    gets 7 samples of 1, and the client's `Download File Size (bytes)` and
    `Traffic Received (bytes/sec)` get one sample of 50000 for the reassembled file, while the
    7 segments are counted one layer down by `UDP.Session Receive Rate (packets)` on the `tpal`
    module `[corrected]`); with Segment Size 400000 or more there is a single packet; `Download Response Time` = time from the open
    request to TPAL's close indication.
16. FTP Command Mix 0% -> only PUTs: request = file size, response 512 bytes.
17. Email send group constant (3), E-Mail Size constant (500): three 500-byte packets on one session,
    the third with command CLOSE and response 16 bytes; receive group constant (3): one 16-byte request
    with a 3-element size list, server returns three 500-byte responses.
18. DB Transaction Mix 100%: all requests are 512 bytes with response = Transaction Size; 0%: all
    entries (request = Transaction Size, response 512). `Response Time (sec)` per transaction = request
    stamp -> response arrival.
19. Remote login: each command produces two responses at the client: echo (command size) then host
    response (Host Traffic outcome); both write a `Response Time (sec)` sample.
20. Print: one packet of File Size with command CLOSE; the server answers only a 64-bit CLOSE_CONFIRM;
    no client response-time statistic exists.
21. Server service time: processing speed 1,000,000 bytes/s, `Overhead` set to 0, FTP GET of 50000 bytes
    -> the response is sent exactly 0.05 s after the complete request arrives (Simple CPU, contention
    already modelled); `Server Ftp.Task Processing Time (sec)` sample = 0.05; with an HTTP request the
    delay is based on the response size, with FTP PUT on the request size. With the default `Overhead`
    1e-6 the service time is `0.05 + normal(1e-6, 1e-14)` (one extra RNG draw per job); with
    `Overhead` 1e-3 it is `0.05 + normal(1e-3, 1e-8)`, and with `Overhead` 1e-7 or 1.5e-6 the overhead
    is still there and still has that mean (the attribute is a double, so a value below the sixth
    decimal must not be lost) `[corrected]`. One `Task Processing Time (sec)` sample is written per
    completed **job**, so an email receive group of 3 (one request, three response packets) and a
    remote login command (echo plus host response) each produce exactly one sample `[corrected]`.
21b. Default transport row: a server with `Supported Services` = one Custom application and the
    `Default` transport row registers two TPAL services (`tcp` and `udp`, same name, port 450 default)
    and one passive session per protocol; Voice and Video register `udp`, every other type `tcp`.
21c. Server popularity: two servers support the same FTP application with `Selection Weight` 30 and
    10 (default 10 if the sub-attribute is left alone); a client with no `Destination Preferences`
    row for that application opens to a "random host" and TPAL's `tpal_serv_select` picks server A
    with probability 0.75 (U(0, 40) draw walked over the registered services in registration order);
    with equal default weights the split is 0.5 / 0.5.
21d. `Server Performance.Load (tasks/sec)` is a gauge: after two client sessions open it reads 2; when
    one of them closes (CLOSE_CONFIRM path or TPAL close indication) the next sample is 1, not 2 and
    not a rate. The per-application `Server Ftp.Load (sessions/sec)` follows the same sequence on an
    open but **lags by one on a close** - it is written before the session count is decremented, so
    the close samples read 2 then 1 where the global gauge reads 1 then 0 `[corrected]`.
21e. `Load (requests/sec)` is a job-occupancy step: a single FTP GET with a 0.05 s service time writes
    1.0 when the job is created and 0.0 when it is destroyed, 0.05 s later - two samples at different
    times, not a value and a 0.0 at the same instant `[corrected]`.
21f. A Print service registers no `Server Print.Traffic Sent (bytes/sec)` and no
    `(packets/sec)` statistic at all (the real model guards both with `strcmp (app_type, "Print")`).

HTTP
22. Light Browsing page (row 0 constant (500), row 1 Small Image x constant (1)), HTTP 1.1: a page is one
    350-byte request for the 500-byte header on a persistent connection, then one request for the inline
    object on the same connection; `Page Response Time` = from the header request to the last object;
    `Downloaded Pages` increments once; the connection expires after Max Idle Period constant (10) s.
23. HTTP 1.0 with 7 inline objects and Max Connections 4: at most 4 simultaneous TCP connections to the
    same server; each object uses a new connection; queued objects start when a connection closes.
24. A new page starting while the previous page is downloading increments `User Cancelled Connections`
    and aborts the open connections.
25. Initial Repeat Probability 1.0 (an explicit 1.0 or the symbol `Research` at 0.9, **not** `None`,
    which is 0.0) and Pages Per Server constant (3): four consecutive pages go to the same server
    before a new weighted choice `[corrected]`. The attribute's own default is the symbol `Browse`
    = 0.6, so the shipped Web Browsing definitions repeat only 60% of the time.

Voice / Video
26. G.711, 1 frame per packet, no silence suppression: packets of 80 bytes every 10 ms starting 20 ms
    after the RTP session is established, continuously until the application end.
27. G.711 (silence), Talk Spurt constant (0.352), Silence constant (0.65): packets at 10 ms spacing for
    at least 0.352 s (the check `now > end_of_speech` happens after sending), then a gap of 0.65 s, repeat.
28. Voice `Packet End-to-End Delay` on a lossless network with one-way delay D equals D + 0.02 + 0.02
    + 0.02 (two 10-ms intervals plus compression and decompression delays of 0.02 each); jitter is 0
    for constant network delay; MOS with zero loss and that delay matches the E-model formula with the
    Quiet room constants (R0 94.77, Is 1.43, Id from D1/D2/D3, dejitter 200 ms fixed, and Ie row 0 of
    the environment = 11/40/10, so Ie = 11 at zero loss) `[corrected]`. A one-off arrival gap longer
    than the dejitter delay raises `MOS Dejitter Loss Rate` even when the end-to-end delay does not
    grow, because the test is on the arrival instants.
29. Video Low Resolution: frames of 17280 bytes (138240 bits) every 0.1 s in both directions, segmented
    at the default 64000-bit Segment Size into 3 TPAL packets (64000, 64000, 10240 bits) per frame
    (`Video Calling Party.Traffic Sent (packets/sec)` counts one sample per frame, the TPAL session
    send rate three `[corrected]`); `Packet Delay Variation` = running population variance of e2e. VCR Quality (253440 bytes = 2027520
    bits) gives 32 packets per frame (31 x 64000 + 43520).
29b. MOS environment rows: `Cell phone in SUV or sedan` uses advantage 10, `Cell phone in building` 5,
    `Land phone - Quiet room` 0, `Hard-to-reach locations` 20; with identical delay/loss the MOS values
    differ exactly by the advantage term through the R -> MOS mapping.
29c. Video signalling sizes: the SETUP packet the calling party sends on ESTAB is 64 bits (8 bytes)
    with `command` 201 and `response count` 0; the called party's CONNECT reply is 512 bits (64 bytes)
    with `command` 202; on a 10 Mbps link the two transmissions therefore take 6.4 us and 51.2 us
    before TCP/UDP/IP/MAC overhead.
29d. Voice environment defaults: a Voice row with `Compression Delay` and `Decompression Delay` left at
    their defaults adds exactly 0.02 + 0.02 s to every end-to-end sample; `Voice Frames per Packet` 2
    with G.729 A gives 20-byte packets every 20 ms and a first packet 25 ms after connect
    (dsp 10 + lookahead 5 + frame 10).

Generators
30. simple_source with defaults sends packets of 1024 bits at t = 10, 11, 12, ... (first at the start
    time); with Stop Time 15 the last packet is the one at t = 14: the STOP interrupt of t = 15 was
    scheduled first (in `init`) and is processed before the generation interrupt of the same instant,
    which `stop` cancels `[corrected]`; `Generator.Packet Interarrival Time (secs)` samples equal the
    drawn interarrivals, including the first one, which `init` drew before scheduling the start
    interrupt - with the default `constant (1.0)` every sample is 1.0 `[corrected]`.
31. bursty_source with constant (5) start, ON constant (10), OFF constant (90), interarrival constant
    (1), size constant (1024) bytes: first packet at t = 95 (after the first OFF period), then every 1 s
    until t < 105, next ON at 195; packets are 8192 bits.
31b. A packet arriving on an input stream of a `bursty_source` is not a START: the ON/OFF schedule must
    not shift to the arrival instant. The model has no transition for it, so it is reported as an
    unexpected interrupt - which is what the real model does too `[corrected]`.
32. ethernet_mac_interface with Lowest = Highest = address 3 sends every packet to MAC 3; with the
    default symbols destinations are uniform over all valid end-node MACs excluding itself; mixed
    Broadcast/non-Broadcast bounds abort the simulation.

Statistics
33. Every rate statistic listed in section 16 is written as (value, 0.0) pairs; names match the table
    byte for byte, including case (`UDP.Traffic Sent (Packets/Sec)` has capitals, `UDP.Session Send
    Rate (packets/sec)` does not).
34. Dimension limits: a node running 101 distinct (profile, FTP application) pairs registers `Client
    Ftp.*` dimensioned statistics for the first 100 only (the 101st still writes the global `Ftp.*`
    statistics); the 33rd Email pair is likewise dropped from `Client Email.*`; HTTP pairs are never
    dropped (no limit).

## 20. Files inspected

`rip/rip_udp_v3.pr.c`, `rip/rip_udp_v3.pr.m`, `rip/udp_dgram_sup.ex.c`, `rip/udp_dgram_v2.pk.m`,
`rip/udp_command_v3.ic.m`, `rip/udp_command_inet.ic.m`, `include/udp_api.h`, `include/udp_dgram_sup.h`,
`ip/inet_encap_req.ic.m`, `ip/inet_encap_ind.ic.m`, `ip/ip_encap_req_v4.ic.m`, `ip/ip_encap_ind_v4.ic.m`,
`tpal/tpal_v3.pr.c`, `tpal/tpal_intf_udp_v3.pr.c`, `tpal/tpal_req.ic.m`, `tpal/tpal_ind.ic.m`,
`tpal/tpal_serv_reg.ic.m`, `include/tpal.h`,
`applications/gna_clsvr_mgr.pr.c`, `applications/gna_profile_mgr.pr.c`, `applications/gna_ftp_mgr.pr.c`,
`applications/gna_ftp_cli.pr.c`, `applications/gna_email_mgr.pr.c`, `applications/gna_email_cli.pr.c`,
`applications/gna_print_mgr.pr.c`, `applications/gna_print_cli.pr.c`, `applications/gna_database_mgr.pr.c`,
`applications/gna_rlogin_mgr.pr.c`, `applications/gna_http_mgr.pr.c`, `applications/gna_http_cli.pr.c`,
`applications/gna_voice_calling_mgr.pr.c`, `applications/gna_voice_called_mgr.pr.c`,
`applications/gna_video_calling_mgr.pr.c`, `applications/gna_video_called_mgr.pr.c`,
`applications/gna_custom_app_mgr.pr.c`, `applications/gna_task_mgr.pr.c`, `applications/gna_phase_mgr.pr.c`,
`applications/gna_phase_cli.pr.c`, `applications/gna_conn_cli.pr.c`, `applications/traffic_engine.pr.c`, `applications/gna_clsvr_mgr.pr.m`, `rtp/rtp.pk.m`, `applications/gna_sup_phase_support.ex.c`,
`applications/gna_load_balancer.pr.c`, `applications/application_config.pr.c`, `applications/application_config.pr.m`,
`applications/profile_config.pr.c`, `applications/profile_config.pr.m`, `applications/task_config.pr.m`,
`applications/gna.pk.m`, `applications/gna_sup_phase_packet.pk.m`, `applications/traffic_engine.pk.m`,
`applications/gna_http_sess_info.ic.m`, `applications/gna_app_feedback_ici.ic.m`, `applications/gna_conn_pk_send_ici.ic.m`,
`applications/gna_sup_phase_ici.ic.m`, `applications/gna_sup_phase_pk_ici.ic.m`, `applications/gna_sup_active_conn_ici.ic.m`,
`applications/gna_sup_passive_conn_ici.ic.m`, `applications/gna_sup_conn_feedback_ici.ic.m`, `applications/traf_engine_app.ic.m`,
`applications/tpal_app_support.ex.c`, `applications/gna_app_support.ex.c`, `applications/gna_support.ex.c`,
`applications/mos_support.ex.c`, `applications/gna_attrib_definer_adv.nd.m`, `applications/gna_profile_config_adv.nd.m`,
`applications/gna_custom_task_config_adv.nd.m`, `include/gna_mgr.h`, `include/gna_api.h`, `include/gna_support.h`,
`include/mos_support.h`, `include/app_const.h`,
`ethernet/ethernet_wkstn_adv.nd.m`, `ethernet/ethernet_server_adv.nd.m`, `ethernet/ethernet_station_adv.nd.m`,
`ethernet/ethernet_mac_interface.pr.m`, `ethernet/eth_sink_v2.pr.m`,
`traf_gen/simple_source.pr.m`, `traf_gen/bursty_source.pr.m`, `manet/olsr_rte.pr.m` (port 698),
and the study notes `docs/opnet-study/01..05*.md`, `AGENT-BRIEF.md`.

---

## 21. Corrections and implementation notes from the `apps` module (wave 3)

Written while implementing `sim/modules/apps` against this specification. Items marked
**[correction]** are fixes to the text above (also marked `[corrected]` in place); items marked
**[ours]** are places where our kernel or module layout forces a different mechanism with the same
observable behaviour, and items marked **[reconcile]** must be agreed with another module.

1. **[correction]** The `Playout Delay` attributes (`Nominal Value`, `Maximum Value`,
   `Minimum Value`) are milliseconds; section 14 now says so.
2. **[correction]** In the MOS delay term, `mean interarrival` is the codec's variable
   packetisation delay times the frames per packet, which the session initialises and only the
   adaptive mode changes - not a measured packet interarrival. In fixed mode the dejitter
   contribution is therefore the nominal playout delay (rounded up to a whole packet), which is what
   acceptance test 28 assumes.
3. **[correction]** `simple_source` and `bursty_source` have an **unforced** `init` state. With a
   forced `init` the model would leave the state during the begsim interrupt, so simple_source would
   send its first packet at t = 0 and bursty_source would begin its first OFF period at t = 0 (its
   first packet would be at t = 90, not at 95 as acceptance test 31 requires).
4. **[correction]** The traffic statistics of a client and the arrival statistics of the server
   count the **complete** application packet, not its segments: the clients write their sent
   statistics before segmenting (one bytes sample of the whole packet, one packets sample) and
   their received statistics only for the reassembled packet, and so does the server on arrival.
   Only the server's response path counts packets per segment. Sections 6.2, 7.6, 9.1 and
   acceptance tests 15 and 29 were corrected; the segments are observable one layer down in the
   TPAL session send/receive rates.
5. **[correction]** Acceptance test 30: no packet is sent at the stop time. The STOP interrupt is
   scheduled in `init`, the generation interrupt of the same instant later, and the `stop` state
   cancels the pending generation.
6. **[ours]** Our kernel orders simultaneous events by (time, priority, module, sequence), not by
   scheduling order, so a model cannot order itself against another module with rounds of t = 0 self
   interrupts the way `gna_clsvr_mgr` does with its six code -1 interrupts. Instead: every begsim
   interrupt (lowest priority value) is processed before any other event of t = 0, so `tpal_v3` does
   all of its initialisation in a forced `init` driven by begsim, and `gna_clsvr_mgr` reads its
   attributes at begsim and does the configuration (service registration, passive opens, profile
   scheduling) on one self interrupt of code -3 at t = 0.
7. **[ours]** **Every** simulation-wide registry is filled **before** the run by
   `apps::load_configuration`, and the process models that would otherwise write them skip that step
   when it happened: the configuration objects' registries (`Application Descriptions`,
   `Profile Descriptions`, `Task Descriptions`, voice tables), the **TPAL address map** (derived from
   every `tpal_v3` module's `Address` attribute or its node's name) and the **TPAL service list**
   (derived from every `gna_clsvr_mgr` module's `Application: Supported Services` rows, with the same
   `All Services` expansion and `tcp+udp` split the server does at run time, and skipping a protocol
   no transport interface child implements). Two partitions may process their t = 0 events in either
   order, so a registry written by one node during the run and read by another node is not
   reproducible: the service list and the address map used to be written during the run (`tpal_v3`'s
   begsim interrupt and `gna_clsvr_mgr`'s t = 0 SERV_REG) and read during the run, which made a
   profile that starts inside the first parallel window give two different results for the same seed.
   With all of them filled up front, nothing writes to any registry while the simulation runs.
8. **[ours]** The TPAL service list is kept in a deterministic total order (service, protocol, port,
   host, node) rather than in registration order, for the same reason. `tpal_serv_select` still
   draws U(0, total popularity) and walks the list, so the selection probabilities are the server
   weights (acceptance test 21c).
9. **[ours]** OPNET hands the result of an OPEN back by writing into the caller's ICI, which is a
   shared pointer there. Our ICIs are copy-on-write values, so `tpal::session_open` reads the result
   from the TPAL process right after the forced remote interrupt returns - the same synchronous
   semantics without a shared mutable ICI.
10. **[ours]** The terminal states of the client processes (`close` of `gna_ftp_cli` and friends,
   `close session` of `gna_database_mgr`) are unforced and have no outgoing transition: their enter
   executive writes the response time and destroys the process. A forced state without an outgoing
   transition is an FSM error in our engine.
11. **[ours]** The `op_sar_*` KP family is not implemented in the process module yet, so the
    application layer carries its own segmentation/reassembly buffer. The segment bookkeeping the
    kernel's buffers hold travels in two added `gna` fields (`seg total bits`, `seg index`); every
    segment is a copy of the complete packet, so the request stamp time (which the server and the
    clients measure response times against) travels with each segment, as it does in the real model.
12. **[ours]** `voice attributes` / `video attributes` and `list of sizes` are structure fields
    holding pointers in the real model. We encode them as strings in the packet (a `k=v|k=v` block
    and a comma-separated list of byte sizes): a pointer cannot cross a partition and is not
    reproducible.
13. **[reconcile]** TPAL: `tpal_v3` lives in this module, with the transport interface children
    behind a `TpalTransport` interface and the built-in `ddp` (Direct Delivery) transport, which
    hands the wrapper packet to the peer node's `tpal` module over a stream (its delay is the
    modelled network latency and the kernel lookahead). `tpal_intf_udp_v3` and `tpal_intf_tcp_v3`
    belong to the `udp` and `tcp` modules and must be contributed through that interface (or TPAL
    moved there); until then every application test runs over `ddp`. The application-facing contract
    is the one specified in sections 5 and 6.4: the `tpal_req` / `tpal_ind` / `tpal_serv_reg` ICIs,
    the command and event codes, a forced remote OPEN, data sends on the application's stream with
    the request ICI installed, and CONF_OPEN / IND_OPEN / IND_CLOSE / IND_ABORT remote interrupts
    carrying the session's indication ICI (which is what lets `gna_clsvr_mgr` route an event to the
    client process that owns the session).
14. **[reconcile]** Voice runs straight over TPAL to remote port 104: there is no RTP module yet, so
    the 96-bit RTP header is missing from the wire size and the RTP sequence number and timestamp
    travel in two added `gna` fields (`rtp sequence`, `rtp timestamp`). When the RTP module lands,
    the voice parties must use it and the jitter statistic must use its timestamps.
15. **[ours]** The destination side of a custom-application phase and the voice/video called parties
    are standing passive client processes that `gna_clsvr_mgr` creates per enabled service, and a
    fresh one replaces the one a remote party takes over. The passive phase client learns the phase
    its statistics belong to from the request packet.
16. **[ours]** `gna_ftp_cli`, `gna_email_cli` and `gna_print_cli` share one implementation (they
    differ only in their packet plan and statistic group), as do `gna_database_mgr` /
    `gna_rlogin_mgr` and the four voice/video parties. Each keeps its own process model name and FSM
    table, so the model inventory of section 2 is unchanged.
17. **[open]** Not implemented: ACE (the `gna_ace_*` models and the ACE tier configuration), the web
    cache (`Cache Hit Rate`, the `rtrv_complete` / `client_closed` states of `gna_clsvr_mgr`), SIP
    and H.323 signalling for voice and the `Control Plane Only` traffic-modelling mode, RSVP
    parameters, LAN nodes (`LAN Supported Profiles`, the `llm` registration), the detailed server
    modelling method (`Advanced Server Configuration`) and `CPU Resource Parameters` other than
    "Contention Already Modeled", the phase timeout actions, `Start Phase After` lists other than
    "Application Starts" / "Previous Phase", the custom application's transport connection
    policies, back-end custom applications (parsed and carried, not executed), application
    demand / traffic engine and `apptrack`, and `bursty_source`'s `Segmentation Size`. The
    attribute tables for most of these are parsed and carried.
18. **[open]** Partly implemented: the adaptive playout mode of the MOS model uses the fixed-mode
    buffer size (the sliding-mean update and the bisection of section 10.3 are not there yet), a
    server's `Type of Service` = "As Requested by Client" is carried but responses do not copy the
    client's ToS (there is no ToS below TPAL on the Direct Delivery transport), and HTTP 1.1 keeps
    one connection per server as section 9.6 describes - it does not open a second one up to
    `Max Connections` while the first is busy (that limit is applied to HTTP 1.0 only).

## 22. Corrections from the wave-3 adversarial review of the `apps` module

Three independent reviewers (correctness, determinism/performance, OPNET fidelity and clean-room)
rebuilt the module and tried to break it. What they found, and what changed. Items that corrected the
text above are marked `[corrected]` in place; the entries here say what the behaviour is now.

1. **The registries are no longer written during the run** (critical). See item 7 of section 21 for
   the mechanism. A failed service or host lookup is now a *recoverable* error rather than a warning
   log line, so an application whose session silently never opens shows up in `Network::errors()` and
   cannot hide from a test that only checks that the run was clean.
2. **Voice and video send their explicit CLOSE packet with a forced send.** `tpal::session_send` posts
   a scheduled stream interrupt to the `tpal` module while `tpal::session_close` runs TPAL's CLOSE
   request synchronously, so a CLOSE sent and a session closed in the same executive meant TPAL
   destroyed the packet ("data for a closed session") and the peer kept streaming into a closed
   session. The CLOSE now goes out with `op_pk_send_forced`, and a party that has closed sends
   nothing more. (Our voice/video parties use the `gna` CLOSE packet because there is no RTP module
   yet; see item 14 of section 21.)
3. **HTTP `Number of Pipelined Requests` <= 0 means every object of the page** (section 9.6).
4. **`Task Processing Time (sec)` is written once per completed job** and **`Load (requests/sec)` is a
   job-occupancy step** (section 7.6).
5. **The server `Overhead` keeps its double value.** It was read as a distribution string, failed to
   parse, and was rebuilt from `std::to_string`, i.e. `%f` with six decimals: every value below 5e-7
   became zero. The mean is now a double and the `normal(m, m^2/100)` the service time draws from is
   built once per service row, numerically - which also removes a per-request format-and-parse from
   the hot path.
6. **A custom-application task that cannot start drives the chain.** An unknown task name (or a failed
   `op_pro_create`) used to leave the serial order with nothing to wait for, so no later task ran and
   the instance never completed. It now schedules its own completion.
7. **`gna_task_mgr` tracks per-phase state** instead of counting finished phases (section 11).
8. **`gna_phase_cli` keys the destination-side request state by (session, request index)** and gives
   every response being paced out its own copy of the response parameters and its own packet counter,
   so the Concurrent request/response pattern cannot overwrite a response that is still going out.
9. **The MOS dejitter test compares arrival instants** (section 10.3).
10. **`bursty_source`'s transition conditions require a self interrupt** (section 15.2).
11. **`simple_source` draws the first interarrival in `init`** (section 15.1, acceptance test 30).
12. **MOS Ie row 0 is 11/40/10** in every shipped environment (section 14, acceptance test 28).
13. **`Initial Repeat Probability`: `None` is 0.0 and the attribute default is `Browse` = 0.6**
    (section 12.1, acceptance test 25). The parser accepts the four symbols by name.
14. **The `HTTP 1.1` symbol row sets Max Connections 2 and Max Idle Period only** (section 12.1).
15. **Only the four PCM / Low Quality voice symbols carry `Type of Service` = Interactive Voice (6)**
    (section 12.1).
16. **The shipped symbol `GSM Qualtiy and Silence Suppressed`** (OPNET's own typo) is accepted
    alongside the corrected spelling (section 12.1).
17. **A Print server registers no `Traffic Sent` statistics** (section 7.6, acceptance test 21f).
18. **The per-application `Load (sessions/sec)` is written before the session count is decremented**
    (section 7.6, acceptance test 21d).
19. **`voice attributes` and `video attributes` are two separate `gna` fields**, as in the real
    format, instead of one merged `attributes` field; `custom app name` and `hit rate` are documented
    as not carried (section 6.1, section 7.6).
20. **Nothing grows with the simulated time any more.** TPAL erases a session record at the end of the
    CLOSE handling and keeps the live sessions in a map keyed by id plus a map of the local ports in
    use, so the per-packet session lookup is O(log n) over the *open* sessions instead of a linear
    scan over every session the run has ever opened. A session resolves its peer output stream once,
    when it learns its remote address, instead of going through the process-wide `AppsEnv` address map
    - behind a single mutex - for every application packet; that lookup was serialising the whole
    packet path and its aggregate throughput *fell* as threads were added. And the instance stores
    free a block when its last holder releases it (the application instance blocks are reference
    counted: the manager plus one reference per child block), so their footprint is the number of
    *concurrently live* instances. `gna_ftp_mgr`/`gna_email_mgr`/`gna_print_mgr` and `gna_http_mgr`
    destroy their process in their end state once their client processes are gone, as the real models'
    `end` states do. The custom application's task and phase blocks moved into the root process,
    because an application `Duration` that expires aborts the manager without tearing its children
    down.
21. **The determinism sweep covers 1/2/4 partitions x 1/2/4/8 threads, both placements (client in
    partition 0 and in partition 1) and a profile that starts at t = 0**, and the digest contains the
    message log as well as the error count - `op_sim_error(Warning, ...)` goes to the log, not to
    `errors()`, so a run in which every session silently failed to open used to digest exactly like a
    healthy one.
