# Behaviour specification: IP layer (ip_dispatch, ip_encap, ip_rte_*, QoS, ICMP) as implemented in OPNET Modeler 14.5

Status: implementation-ready behaviour spec, written from a clean-room study of the real
OPNET 14.5 standard model library (`~/opnet_std/std/`, read-only). Nothing in this document is
copied from OPNET files; only names, numbers, orderings and observable behaviour are recorded,
in my own words. Every fact is tagged with the file it was verified in, e.g. `[ip_rte_support.ex.c]`,
or marked **inferred** where I reasoned rather than read.

Files inspected (all under `~/opnet_std/std/`): `ip/ip_dispatch.pr.c`, `ip/ip_dispatch.pr.m`,
`ip/ip_encap_v4.pr.c`, `ip/ip_rte_support.ex.c`, `ip/ip_rte_central_cpu.pr.c`,
`ip/ip_rte_distrib_cpu.pr.c`, `ip/ip_rte_slot.pr.c`, `ip/ip_rte_cloud.pr.c`,
`ip/ip_output_iface.pr.c`, `ip/ip_icmp.pr.c`, `ip/ip_icmp_pk_support.ex.c`, `ip/ip_observer.pr.c`,
`ip/ip_frag_sup_v3.ex.c`, `ip/ip_cmn_rte_table.ex.c`, `ip/ip_rte_table_v4.ex.c`,
`ip/ip_rte_sup_v4.ex.c`, `ip/ip_qos_support.ex.c`, `ip/ip_qos_attr_def_support.ex.c`,
`ip/ip_attr_def_support.ex.c`, `ip/ip_attribute_definer.pr.m`, `ip/ip_dgram_v4.pk.m`,
`ip/ip_icmp.pk.m`, `ip/ip_icmp_echo.pk.m`, `ip/ip_gre.pk.m`, `ip/*.ic.m` (encap/rte/arp/mac/qos/
slot/ext_route/fail_rec/table_import), `ip/IP Attribute Config.nd.m`, `ip/QoS Attribute Config.nd.m`,
`inet/ethernet4_slip8_gtwy_adv.nd.m`, `ethernet/ethernet_wkstn_adv.nd.m`,
`utilities/oms/oms_qm.ex.c`, `utilities/oms/oms_buffer_pk.ex.c`, `include/ip_dgram_sup.h`,
`include/ip_rte_v4.h`, `include/ip_rte_support.h`, `include/ip_cmn_rte_table.h`,
`include/ip_rte_table_v4.h`, `include/ip_rte_sup_v4.h`, `include/ip_qos_support.h`,
`include/ip_qos_defs.h`, `include/ip_qos_constants.h`, `include/ip_higher_layer_proto_reg_sup.h`,
`include/ip_support.h`, `include/ip_icmp_pk.h`, `include/ip_frag_sup_v3.h`, `include/ip_observer.h`,
`include/ip_addr_v4.h`, `include/oms_qm.h`, `include/oms_data_def_ds_defs.h`, plus the study notes
in `/home/user/netlab/docs/opnet-study/*.md`.

Second-pass verification (same session, before commit): every numbered formula in section 18, the
FSM tables of all eight processes, the statistic registration list (all `op_stat_reg` call sites in
the IP sources), the fragmentation arithmetic, the TTL/hop-count rules, the route-table delete and
backup-promotion path, the RED/WFQ/CAR code and the default QoS profile numbers were re-read against
the source files; the only correction needed was the CAR debt initialisation (14.7, 20.17).

Third pass (independent fact-check, ~45 facts re-derived from the install): four errors were found
and corrected — (a) the reassembly buffer **does** have a 120 s timed flush (10.5, 18, 20.4, test 15;
the earlier text claimed the constant was unused); (b) the failure/recovery transition of
`ip_dispatch` is keyed on the observer codes -9001..-9004, not on the unused constant -99 (6.1, 12.4,
13.9, 18); (c) the distributed CPU's service-completion event is a process interrupt from the CPU
resource manager, not a self interrupt (12.2); (d) the built-in "Default" ping pattern that is
registered when no "IP Attribute Config" node exists is stored under a database key the ICMP process
never reads, so in OPNET it is unreachable (15.2, 20.20, test 36). Minor gaps filled: route-table
threshold initialisation (13.1), protocol numbers 59/60 (7.1), the recursion bound wording (13.3).

Fourth pass (while implementing the module, wave 3): two further errors were found in the install
and corrected — (a) the byte limit of the output-queue enqueue test is the interface attribute
`Buffer Size`, not `Hold Queue Capacity`, which is a limit in *packets* and whose outbound value
sets the aggregate and (for FIFO) the per-queue packet limit, defaulting to 500 rather than the
profile's 100 (14.3, new 14.3a, 20.30, test 24); (b) when a queue has `CE Marking` enabled, a
packet RED selected for a drop is never dropped at all, so a datagram without ECT is enqueued
unmarked instead of being dropped as RFC 3168 §6.1.2 requires (14.3, 14.6, 20.22, test 22). A
documentation gap was also closed: the "Ping Traffic" model attribute the comments in
`ip_icmp.pr.c` refer to does not exist; the specifications come from demand-flow objects (15.2).
Sections 20.23 to 20.31 record the deviations our implementation makes and what it leaves out.

Scope of this spec: IPv4 unicast/broadcast forwarding, interface table, common route table (FIB),
static/default routes, fragmentation/reassembly, TTL, ICMP echo ("ping"), processing-delay models
(central/slot/cloud), output queuing (FIFO/PQ/CQ/WFQ/WRR/MWRR/DWRR/MDRR, RED/WRED, LLQ, CAR,
marking), ToS handling, attributes and statistics. IPv6, multicast (IGMP/PIM), MPLS, VPN/VRF, NAT,
firewall/PIX, MANET, tunnels, HAIPE, load balancer and "bgutil" background traffic are noted only
where they touch the forwarding path; they are out of scope for the first implementation.

---------------------------------------------------------------------------------------------------

## Table of contents

1. Module and process inventory
2. Node-model wiring (streams, modules)
3. Data model: interface table, module data, per-packet routing record
4. Packet formats
5. ICI formats
6. Process `ip_dispatch` (root): state table and initialisation phases
7. Process `ip_encap_v4`: state table and encapsulation/decapsulation rules
8. Forwarding pipeline (`ip_rte_packet_arrival` -> service -> `ip_rte_packet_send`)
9. Destination resolution (host vs. gateway), broadcast rules, TTL, source address
10. Fragmentation, link-header adjustment, reassembly
11. Delivery to higher layers (`ip_dispatch_forward_packet`) and ICMP demux
12. Processing-delay models: `ip_rte_central_cpu`, `ip_rte_distrib_cpu` + `ip_rte_slot`, `ip_rte_cloud`; `ip_observer`
13. Common route table (FIB): structure, insertion rules, lookup, next-hop choice, default routes, static routes, directly-connected routes, failure/recovery
14. Output queuing and QoS: `ip_output_iface`, classification, enqueue tests, scheduling algorithms, RED/WRED, LLQ, CAR, marking, default profiles
15. ICMP (`ip_icmp`): state table, ping traffic specification, packet construction, statistics
16. Attribute tables (node, process and simulation attributes)
17. Statistics tables (exact names, units, when written)
18. Timers, constants and formulas (summary)
19. Interactions with neighbouring layers (streams, ICIs, remote/process interrupts, registry)
20. Known simplifications and deviations from the RFCs
21. Acceptance tests our C++ implementation must pass
22. Verification index

---------------------------------------------------------------------------------------------------

## 1. Module and process inventory

| Process model | Lives in | Role | Verified in |
|---|---|---|---|
| `ip_dispatch` | the `ip` processor module (one per node) | Root IP process: reads attributes, builds the interface table and the common route table, auto-addressing, spawns all child processes, hands packets between children and the higher layer, failure/recovery handling, end-to-end statistics | `ip_dispatch.pr.c` |
| `ip_rte_central_cpu` | child of `ip_dispatch` (Processing Scheme = Central Processing, non-cloud) | Takes over every packet stream interrupt of the module, runs the forwarding decision, models a single forwarding CPU with one memory buffer, then sends | `ip_rte_central_cpu.pr.c` |
| `ip_rte_distrib_cpu` | child of `ip_dispatch` (Processing Scheme = Slot Based Processing) | Central "routing CPU" that handles packets from the higher layer and packets handed over between slots; creates one `ip_rte_slot` child per slot with connected interfaces | `ip_rte_distrib_cpu.pr.c` |
| `ip_rte_slot` | child of `ip_rte_distrib_cpu`, one per populated slot | Per-slot CPU with an incoming and an outgoing buffer; forwards packets to other slots through the central CPU | `ip_rte_slot.pr.c` |
| `ip_rte_cloud` | child of `ip_dispatch` when the node is an "IP cloud" (or HAIPE) | Zero-service-time forwarding with a per-port FIFO plus a random "packet latency" and a discard ratio | `ip_rte_cloud.pr.c` |
| `ip_output_iface` | child of `ip_dispatch`, one per interface with a QoS scheme | Output queuing (FIFO/PQ/CQ/WFQ/WRR/MWRR/DWRR/MDRR), RED/WRED, LLQ policing, RSVP queues; emits the packet after service | `ip_output_iface.pr.c` |
| `ip_icmp` | child of `ip_dispatch` (always created after routing info distribution) | ICMP echo request generation ("ping" demands), echo reply, response-time statistics | `ip_icmp.pr.c` |
| `ip_observer` | child of `ip_dispatch` | Receives node/link failure and recovery interrupts and re-dispatches them to registered IP clients | `ip_dispatch.pr.c`, `ip_observer.h` |
| `oms_basetraf_src`, `ip_security_demand_src` | children of `ip_dispatch` when demands exist | Background-utilisation tracer packets; out of scope | `ip_dispatch.pr.c` |
| `ip_igmp_host`, `ip_igmp_rte_intf`, `ip_pim_sm`, `ip_custom_mrp`, `manet_mgr`, `mpls_mgr`, `mobile_ip_mgr`, `ipv6`, `ipv6_ra_*`, `ip_grouping` | optional children | multicast, MANET, MPLS, mobility, IPv6, link aggregation; out of scope | `ip_dispatch.pr.c` |
| `ip_encap_v4` | the `ip_encap` processor module | Protocol multiplexer between IP and the transports/routing protocols: builds the IP datagram from a transport PDU + ICI, and strips it on the way up | `ip_encap_v4.pr.c` |
| `ip_arp_v4` | one `ARPn` module per LAN interface | Address resolution; receives `ip_arp_req_v4` ICIs from IP; sends `ip_arp_ind_v4` ICIs up (not specified here beyond the ICI contract) | `ip_arp_v4.pr.c` |
| `ip_attribute_definer` / `qos_attribute_definer` | utility nodes "IP Attribute Config", "QoS Attribute Config" | Network-wide attribute database: compression schemes, ping patterns, route table export, queuing/CAR profiles | `IP Attribute Config.nd.m`, `QoS Attribute Config.nd.m` |

All support code lives in `ip_rte_support.ex.c` (forwarding decisions), `ip_cmn_rte_table.ex.c`
(route table), `ip_qos_support.ex.c` + `oms_qm.ex.c` (QoS), `ip_frag_sup_v3.ex.c` (reassembly),
`ip_dgram_sup.ex.c` (datagram fields), `ip_icmp_pk_support.ex.c` (ICMP packet helpers).

---------------------------------------------------------------------------------------------------

## 2. Node-model wiring (streams, modules)

Router example `ethernet4_slip8_gtwy_adv` [ethernet4_slip8_gtwy_adv.nd.m]: processor modules
`ip` (ip_dispatch), `ip_encap` (ip_encap_v4), `tcp` (tcp_manager_v3), `udp`, `tpal` (tpal_v3),
`rip` (rip_udp_v3), `ospf` (ospf_v2), `igrp`, `eigrp`, `bgp`, `isis`, `rsvp`, `rrp`, `dhcp`,
`ldp`, `ARP0..3` (ip_arp_v4), `mac0..3` (ethernet_mac_v2 queues), 8 serial ports connected
directly to `ip`. Named packet streams: `ip_to_ip_encap`, `ip_encap_to_ip`, `ip_encap_to_ospf`,
`ospf_to_ip_encap`, `ip_encap_to_udp`, `udp_to_ip_encap`, `ip_encap_to_igrp`, `igrp_to_ip_encap`,
`ip_encap_to_eigrp`, `eigrp_to_ip_encap`, `ip_encap_to_rsvp`, `rsvp_to_ip_encap`,
`ip_encap_to_isis`, `isis_to_ip_encap`, `udp_to_rip`, `rip_to_udp`, `tcp_to_bgp`, `bgp_to_tcp`,
`macN_to_ARPN`, `ARPN_to_macN`, `eth_port_rx_N_to_macN0`, `macN_to_eth_port_tx_N0`.
Host example `ethernet_wkstn_adv` [ethernet_wkstn_adv.nd.m]: `application` (gna_clsvr_mgr),
`tpal`, `tcp`, `udp`, `rip`, `rsvp`, `ip_encap`, `ip`, `arp`, `mac`, `hub_rx_0`/`hub_tx_0`.

Stream indices are never hard-coded: `ip_encap` discovers its neighbours through the process
registry (every neighbour registers a `protocol` attribute) and asks the topology package for the
input/output stream pair to each neighbour [ip_encap_v4.pr.c]. `ip_dispatch` likewise discovers the
single `ip_encap` neighbour and stores `instrm_from_ip_encap` / `outstrm_to_ip_encap`
[ip_dispatch.pr.c]. Interface <-> stream mapping is derived from the node topology (the stream that
reaches a transmitter/receiver carries an "ip addr index" extended attribute) and stored per
interface as `in_port_num`/`port_num` [ip_rte_v4.h, ip_dispatch.pr.c].

Node-level attribute aliases (how the GUI exposes the ip module) [ethernet4_slip8_gtwy_adv.nd.m]:
`IP Gateway Function` -> `ip.gateway`; `IP Routing Parameters` -> `ip.ip router parameters`;
`IP Host Parameters` -> `ip.ip host parameters` (hosts); `IP Processing Information` ->
`ip.ip processing information`; `IP QoS Parameters` -> `ip.ip qos parameters`;
`IP Multicast Parameters` -> `ip.ip multicast information`; `IPv6 Parameters` -> `ip.ipv6 parameters`;
`Slot Information` -> `ip.ip slot information`; `IP Forwarding Table` (report export) ->
`ip.IP Forwarding Table`.

---------------------------------------------------------------------------------------------------

## 3. Data model

### 3.1 Interface table [ip_rte_v4.h, ip_rte_support.h]

The node keeps one array of interface records (physical interfaces followed by their
sub-interfaces, loopbacks, tunnels, VLAN and aggregate interfaces). Ordering rule: IPv4-only
interfaces first, then dual-stack, then IPv6-only; `num_ipv4_interfaces` counts the first two
groups. An "interface table index" (`intf_index`) is the position in this array and is the handle
used everywhere (ICIs, route table port info, QoS data array).

Per-interface record fields that matter for forwarding:

| Field | Meaning | Source |
|---|---|---|
| address range (address + mask), network address | primary IPv4 address; secondary addresses in a side table | ip_rte_v4.h |
| `full_name` | interface name (`IF0`, `Loopback`, `Serial1.0`, ...) | ip_rte_v4.h |
| `mtu` | bytes, from attribute `MTU` | ip_dispatch.pr.c |
| `routing_protocols_lptr` | protocols enabled on the interface (`Routing Protocol(s)`) | ip_dispatch.pr.c |
| `load_bits`, `load_bps`, `reliability` (1.0), `delay` | metrics for IGRP/EIGRP | ip_rte_v4.h |
| `comp_info` | compression scheme (default "None") | ip_dispatch.pr.c |
| `queuing_scheme` | None/FIFO/WFQ/PQ/CQ/WRR/RR/MWRR/DWRR/MDRR | ip_qos_support.h |
| `output_iface_prohandle` | the `ip_output_iface` child when a scheme is configured | ip_rte_v4.h |
| `user_metrics` | Bandwidth (kbps), Delay (10 us units), Reliability, Load from `Metric Information` | ip_rte_v4.h |
| `filter_info_ptr`, `policy_routing_name` | ACL packet filters and policy routing (routers only) | ip_dispatch.pr.c |
| physical part: `intf_type` (Unspec/Dumb/Smart), `ip_addr_index` (row in Interface Information), `port_num`/`in_port_num` (streams), `slot_index`, `connected_link_objid`, `link_bandwidth` (bps), `intf_status` (Active/Shutdown/Loopback/Tunnel/Unconnected/Group), `link_status` (0 failed /1 up), `lower_layer_type` (LAN/FR/ATM/PPP), sub-interface array | ip_rte_v4.h |

"Dumb" interfaces (point-to-point serial/SLIP/PPP) cannot consume an ICI; "Smart" ones (LAN with
ARP, ATM, FR) receive the `ip_arp_req_v4` ICI with the next hop [ip_rte_v4.h, ip_rte_support.ex.c].
Logical interfaces (loopback, tunnel, VLAN) have stream index -1 (`IPC_PORT_NUM_INVALID`).

Interface table index constants [ip_rte_support.h]: invalid interface -50; Null0 pseudo-interface
-10; LSP -20; LDP binding -30; MPLS 6PE -35; MPLS -40; broadcast on all interfaces -1; central CPU
slot id 1; "forward to central" slot -2. Minor port (sub-interface index): physical = -1, invalid
= -50, default minor port 0 [ip_rte_v4.h, ip_cmn_rte_table.h].

### 3.2 Module data (shared by all IP children) [ip_rte_support.h]

Node/module ids, root process handle, ICMP process handle, the interface table, the common route
table, the static route table, `instrm_from_ip_encap`/`outstrm_to_ip_encap`, counts of interfaces,
index of first loopback interface, `gateway_status`, per-address-family default route address and
interface index, `processing_scheme` (Centralized / Slot Based), all statistic handles, routing
protocol bit flags, `dgram_id` (per-node datagram identification counter), `service_rate`
(pps or bps of the forwarding CPU), `passive_rip`, the per-interface QoS data array, `rsvp_status`,
ACL/route-map tables, error/warning callbacks, three segmentation/reassembly buffers
(fragment, re-fragment, reassemble), node flags (LAN, firewall, cache server, mcast router, cloud,
dual MSFC, IOS XR, HAIPE).

### 3.3 Per-packet routing record ("ip_rte_ind_v4" ICI payload) [ip_dgram_sup.h]

Every datagram inside the IP module carries an ICI of format `ip_rte_ind_v4` whose single
attribute `rte_info_fields` points to a record with: receiving interface address, major port
(= `ip_addr_index` of receiving interface), minor port received, receiving interface table index,
slot index, `processed` flag, destination address, next-hop address, output stream, output slot,
input MTU, multicast major/minor port, input stream, interface type of output interface,
`pkt_dest_type` (1 unicast, 2 multicast, 3 broadcast), `pkt_insertion_time`, incoming interface
load/speed/reliability (for IGRP/EIGRP), output MTU, `broadcast`, `higher_layer`, `destroy_pkt`,
output interface index, output sub-interface index, compression/decompression delay, decompress
flag, compressed size, proxy delay, VPN delay, MPLS redirect flags, tracer info, `drop_reason`
string, MANET redirect, VRF name, HSRP virtual addresses, `input_intf_name`, route-map set info
(queue number, forwarding class, loss priority, policer name).

---------------------------------------------------------------------------------------------------

## 4. Packet formats

### 4.1 `ip_dgram_v4` [ip_dgram_v4.pk.m, ip_dgram_sup.h]

| Field | Type | Size (bits) | Default | Notes |
|---|---|---|---|---|
| `fields` | structure | 160 | unset | the IPv4 header; carries a C structure (see below). 160 bits = 20 bytes header. For IPv6 the model uses 320 bits. |
| `options` | structure | 320 | unset | only set when the Record Route option is used (ping) |
| `data` | packet | inherited | unset | encapsulated transport PDU; the IP packet's bulk size is set to the payload size so the header is accounted exactly once |
| `MPLS Shim Header` | structure | 32 | unset | present only on labeled packets |
| `MPLS Info` | structure | 0 | unset | bookkeeping |

Numbered zero-size pseudo-fields: VRF index (1000), route record (500), 6PE marker (501)
[ip_dgram_sup.h].

Header structure contents (modelled header fields): `orig_len` (bytes of the whole datagram
payload as created), `ident`, `frag_len` (bytes of payload in this fragment), `ttl`, `src_addr`,
`dest_addr`, `protocol`, `tos` (full 8-bit ToS/DSCP byte), `offset` (fragment offset in bytes),
`CE`, `ECT` (ECN, RFC 3168), `DF`. Simulation-only fields: `frag` flag, `connection_class`,
internal (fast) source/destination address indices, compression method, `original_size`,
`options_field_set`, `tunnel_pkt_at_src`, `decompression_delay`, `next_addr`, tunnel addresses,
VPN stamp time, `icmp_type`, `encap_count`, IPv6 extension-header list, a pointer to the source
node's "Number of Hops" statistic handle [ip_dgram_sup.h]. Not modelled at all: header checksum,
IHL, total-length field (derived), flags other than DF/MF-equivalent `frag`, real option bytes.

Total size on the wire = 160 bits header (+320 option bits if set) + payload bits (+32 shim)
[ip_dgram_v4.pk.m]. On PPP links 56 bits of PPP overhead are added when leaving IP and removed
when entering IP [ip_rte_v4.h, ip_rte_support.ex.c]. Ethernet/other L2 overhead is added by the
MAC models, not by IP.

### 4.2 `ip_icmp` [ip_icmp.pk.m, ip_icmp_pk.h]

| Field | Type | Size | Notes |
|---|---|---|---|
| `fields` | structure | computed dynamically (0 for echo; 288 for destination-unreachable; 64/128/192 for IPv6 ND messages) | message type + union of message bodies |
| `echo_packet` | packet | inherited | set only for echo request/reply; holds an `ip_icmp_echo` packet |

Message type codes used by the model [ip_icmp_pk.h]: Destination Unreachable 3, Echo Request 128,
Echo Reply 129, Router Solicit 133, Router Advertise 134, Neighbor Solicit 135, Neighbor Advertise
136 (the ICMPv6 numbering is used for both families inside the model).

### 4.3 `ip_icmp_echo` [ip_icmp_echo.pk.m]

| Field | Type | Size (bits) | Default | Notes |
|---|---|---|---|---|
| `type` | integer | 8 | set | 8 = echo request, 0 = echo reply |
| `code` | integer | 8 | set | 0 |
| `checksum` | integer | 16 | set | size contributor only |
| `identifier` | integer | 16 | set | model uses it as the index of the ping specification at the source |
| `sequence number` | integer | 16 | set | starts at 0, +1 per request of a specification |
| `source module objid` | floating point | 0 | -1 | object id of the originating node's ip module (simulation-only; -1 = unknown/SITL) |

Field sizes 8/8/16/16/16/0 were read from the size strings in the binary format file (header = 64 bits
= 8 bytes) [ip_icmp_echo.pk.m]. The configured ping "Packet Size" (bytes) is modelled as bulk size of
this packet; total ICMP size = 64 bits + 8 * packet_size [ip_icmp.pr.c]. The IP header field `orig_len` is set to packet_size + 8
[ip_icmp.pr.c].

### 4.4 `ip_gre` [ip_gre.pk.m]: `hdr_fields` structure + `payload` packet (inherited); GRE base header
32 bits plus 32 optional bits [ip_rte_v4.h]. Out of scope.

---------------------------------------------------------------------------------------------------

## 5. ICI formats (attribute name, type, default)

`ip_encap_req_v4` (transport -> ip_encap) [ip_encap_req_v4.ic.m]: `connection_class` int 0;
`dest_addr` int (IPv4); `multicast_major_port` int; `Type of Service` int 0; `src_addr` int
-16843010 (= 0xFEFEFEFE, meaning "unspecified, let IP choose"); `RSVP Packet Route Info` structure
NIL; `multicast_minor_port` int 0; `TTL` int 32; `ECN` int 0; `out_intf_index` int -50; `version` int 4;
`src_mac_addr` int -1; `vrf_index` int -1.
`inet_encap_req` [inet_encap_req.ic.m]: same but `dest_addr`/`src_addr` are structures
(InetT_Address) and `version` defaults to 6.

`ip_encap_ind_v4` (ip_encap -> transport) [ip_encap_ind_v4.ic.m]: `src_addr` int; `interface_received`
int; `iface_mtu` int; `iface_reliability` dbl; `iface_load` dbl; `iface_speed` dbl; `Type of Service` int 0;
`dest_addr` int; `major_port_received` int; `minor_port_received` int; `congestion_experienced` int 0;
`incoming_intf_index` int -50; `vrf_index` int -1. `inet_encap_ind` is the InetT_Address variant.

`ip_rte_req_v4` (ip_encap -> ip, installed with the packet) [ip_rte_req_v4.ic.m]:
`multicast_major_port` int; `multicast_group_address` int; `type` int 0; `RSVP Packet Route Info`
structure; `RSVP Traffic Control Request` structure; `multicast_minor_port` int;
`mcast_type` int undefined; `multicast_application_port` int -1; `out_intf_index` int -50;
`src_mac_addr` int -1.

`ip_rte_ind_v4` (attached to every datagram inside IP, and to packets handed to ip_encap)
[ip_rte_ind_v4.ic.m]: `rte_info_fields` structure (see 3.3); `rte_map_set_info` structure.

`ip_arp_req_v4` (ip -> ARP, with the outgoing packet) [ip_arp_req_v4.ic.m]: `next_addr` structure
(InetT_Address pointer); `minor_port` int 0; `src_mac_addr` int -1; `destroy_after_arping` int 0.
`ip_arp_ind_v4` (ARP -> ip, with incoming packet) [ip_arp_ind_v4.ic.m]: `minor_port` int -1;
`tunnel_index` int -50 (not used; -1 = tunnel not found).
`ip_mac_req` [ip_mac_req.ic.m]: `dest_addr` int -1; `protocol_type` int 0; `vlan_id` int 0;
`src_mac_addr` int -1; `hsrp_info` structure NIL.

`ip_qos_info` (ip -> ip_output_iface -> ARP) [ip_qos_info.ic.m]: `next_addr` structure;
`arrival_time` dbl 0; `pkt_txtype` int 1; `virtual_arrival_time` dbl 0; `incoming_iface` int -1;
`minor_port` int 0; `traffic_class` int 0; `src_mac_addr` int -1; `rte_map_set_info` structure;
`outstrm` int.

`ip_rte_slot` (central CPU <-> slot) [ip_rte_slot.ic.m]: `packet` structure NIL.
`ip_ext_route` (route table -> routing protocol, redistribution) [ip_ext_route.ic.m]: `redist info`
structure. `ip_fail_rec_ind` [ip_fail_rec_ind.ic.m]: `source_objid` int; `intrpt_type` int.
`ip_rte_table_import` [ip_rte_table_import.ic.m]: `Start Marker`, `End Marker` ints.

---------------------------------------------------------------------------------------------------

## 6. Process `ip_dispatch` (root)

### 6.1 State table [ip_dispatch.pr.c]

All states are unforced; initialisation advances by self-interrupts scheduled at the current
time so that all IP modules in the network complete each phase before any starts the next.

| # | State | Forced? | Enter executive | Exit executive | Transitions (condition -> target / action) |
|---|---|---|---|---|---|
| 0 | `init` | no (initial) | phase-1 init (see 6.2); clears the IP-flow/LSP route dump files once per simulation | record interrupt type | SELF -> `wait` / wait-for-registrations work |
| 1 | `wait` | no | – | record interrupt type; initialise the MPLS LSP table (no-op without MPLS) | SELF -> `wait_1` |
| 6 | `wait_1` | no | schedule self-interrupt now | record type | SELF -> `wait_2` |
| 7 | `wait_2` | no | schedule self-interrupt now | record type | SELF -> `cmn_rte_tbl` / phase-2 init (6.3) |
| 2 | `cmn_rte_tbl` | no | schedule self-interrupt now | record type | SELF and node has >=1 interface -> `init_too` / distribute routing info (6.4); node has 0 interfaces -> `inactive` |
| 3 | `init_too` | no | schedule self-interrupt now | cleanup of auto-addressing, discover `ip_encap` streams, create QoS/output children and the routing child, load balancer init, HAIPE exports | SELF -> `idle` |
| 4 | `idle` | no | – | capture interrupt type/code, determine invoker (direct interrupt vs. invoked by a child) | CHILD_INVOCATION (indirect invocation) -> `idle` / forward packet (11); STRM_INTRPT (stream interrupt reaching the parent) -> `idle` / destroy + log unknown input stream; MCAST_RSVP_VPN (remote interrupt from an application/RSVP/VPN) -> `idle`; FAIL_REC (direct invocation whose interrupt code is one of the observer codes -9001..-9004, delivered by `ip_observer` as a forced remote interrupt) -> `idle` / failure-recovery handling (13.9); DYN_ASSIGNMENT (remote interrupt, DHCP address assignment) -> `idle`; MANET_GRP -> `idle` |
| 5 | `inactive` | no | print trace "no active interfaces" | destroy any packet that arrives | default -> `inactive` |

Transition macros [ip_dispatch.pr.c]: SELF_NOTIFICATION = self interrupt; INACTIVE = total interface
count is 0; CHILD_INVOCATION = invoked indirectly by a child process; STRM_INTRPT = stream interrupt
delivered to the parent (only happens for streams that were not registered to a child, i.e. an
interface missing from the table); FAIL_REC = direct invocation with an interrupt code strictly
between -9010 and -9000 (the window reserved for the observer codes of 12.4). A constant -99
("IP fail/rec code") is defined in the process but never used; MANET_GRP covers remote codes in
[-9000, 0), MCAST_RSVP_VPN remote codes >= 0, DYN_ASSIGNMENT the remote code -10000.

### 6.2 Phase-1 initialisation (`init` enter) [ip_dispatch.pr.c]

In order: install module memory shared with children; init default routes to invalid; init
address/datagram/ICMP packages; init state variables; init the global address table ("NATO" fast
address <-> IP address table); register statistics (17.1); init notification-log handles; read
`ip processing information`.`Processing Scheme` (0 = Central, else Slot Based); detect firewall /
IP cloud / HAIPE node flags; read `gateway`; locate the parameters attribute (`ip router parameters`
on routers, `ip host parameters` on hosts); read IPv6 and `ip qos parameters` compound ids;
register in the process registry (6.6); routers: parse ACL/prefix-list tables, `passive_rip`=false,
read MPLS info; hosts: read `Passive RIP Routing` and the MANET protocol; register the global
address table; schedule self-interrupt at now; create the ARP request ICI (its `next_addr` points at
a module-level address so it need not be allocated per packet); read simulation attribute
`IP Routing Table Export/Import`; read `ip multicast information` (`Multicast Routing`,
`Multicast Routing Protocol`); vendor name/OS version; dual-MSFC check; end-to-end statistics init
(17.1); read simulation attribute `IPv6 Configuration`.

`wait` exit (wait-for-registrations): misconfiguration check (routers), ensure attribute-database
defaults exist (compression schemes, ping patterns: 16.6) when no "IP Attribute Config" node is
present, open the OT (table) export file, decide whether the node is a LAN object (a `lan_mac`
process registered in the same node), build the link<->interface table from topology for fixed
nodes, build the radio interface list, schedule next phase, decide whether background traffic
demands exist.

### 6.3 Phase-2 initialisation (`wait_2` exit) [ip_dispatch.pr.c]

Routers: abort if any node was flagged misconfigured; build route-map and firewall-filter tables;
spawn `ipv6` if IPv6 interfaces exist and the global attribute is "Consider"; build per-interface
lookup tables for PIM/IGMP/RSVP attributes. Then for every row `i` of `Interface Information`
(plus loopback/tunnel/aggregate rows): determine status (Active/Shutdown/Loopback/Tunnel/Group);
for physical rows find in/out stream and interface type from topology, warn and skip rows with no
output stream; aggregate-member detection; read `Routing Protocol(s)`; run auto-addressing
(`IP Interface Addressing Mode` not Manual) or resolve unnumbered interfaces; read `Address`,
`Subnet Mask`; an Active interface whose link object is invalid, that is not radio/unnumbered and
whose address is neither "Auto Assigned" nor "No IP Address" becomes **Unconnected**; rows still
"Auto Assigned" are skipped unless this is the last interface of an otherwise address-less node
(then a stand-alone address is created and the node is marked unconnected); "No IP Address" ->
0.0.0.0/255.255.255.255; read `MTU`; `Compression Information` (default "None" for loopback/
tunnel); multicast enabled if OSPF/OSPFv3/EIGRP runs on the interface, else hosts use
`Multicast Mode`; create the record, store addr index, network address, MTU, streams, name;
unnumbered info; `Interface Speed` (kbps -> bps) for unconnected/group/radio interfaces on routers;
MANET flags; packet filter + `Policy Routing` (routers); `Routing Instance` (VRF); register
address and network in the global address table; compression scheme lookup (unknown -> warning,
"None"); link `data rate` -> `link_bandwidth`, link `condition` -> `link_status` (no link => up);
routers read `Metric Information` (Bandwidth "Link Bandwidth" = data rate/1000 kbps); RSVP info;
set routing-protocol bit flags; `load_bits=load_bps=0`, `reliability=1.0`; slot index unspecified;
interface type; Shutdown interfaces collected for one log message; `Layer 2 Mappings`; sub-interface
rows (`Subinterface Information`), secondary addresses. After the loop: VLAN virtual interfaces,
`Local Policy`, tunnel attributes (tunnel MTU reduced by outer header 20 bytes + GRE header; clamp
to 21 bytes with a log), shutdown log, dual-MSFC, build the flat interface array and the
stream->interface and stream->slot arrays, create the common route table (13.1) and the static route
table, router-id as local network for all-unnumbered OSPF routers, verify no address overlap, wake
routing protocols (6.5), add static-route networks to the global address table; routers: read
`Autonomous System Number` (auto -> allocated) and `Router ID` (auto -> computed), spawn
`ip_grouping` if aggregates; spawn `oms_basetraf_src` and `ip_security_demand_src` when demands
touch the node; MPLS interface info; spawn `ip_observer` and register for FAIL/RECOVER interrupt
types and for "this node" + "all local links" failure events; routers: MPLS/VPN/PIX/NAT init;
routers/MANET: export the common route table if requested.

### 6.4 Distribute routing info (`cmn_rte_tbl` -> `init_too` action) [ip_dispatch.pr.c]

Routers (or passive-RIP hosts) not importing tables: insert directly-connected (and /32 local)
routes (13.7). Hosts: process `Default Route` (and `IPv6 Default Route`) (13.5). Routers/MANET
hosts: parse `Static Routing Table` (13.6) and publish a "routing information" registry attribute
with the static table's install procedure. Routers: parse default networks, warn if the unsupported
`Default Gateway` attribute is set. Export interface addresses if the addressing mode says so.
**Create the ICMP child** (15). Import forwarding table if `IP Routing Table Export/Import` = Import.
Multicast children (PIM-SM start time >= 5 s), RSVP wake-up, MPLS manager, HAIPE.

### 6.5 Waking the routing protocols [ip_dispatch.pr.c]

For each protocol bit set on at least one interface (order checked from bit 5 down to bit 0:
IS-IS, EIGRP, BGP, OSPF, IGRP, RIP; RIPng shares the RIP module), find the single process in this
node registered with `protocol` = `isis|eigrp|bgp|ospf|igrp|rip` (missing -> log, except BGP) and
schedule a **remote interrupt** to that module at the current time with code 0 ("operate") or code 1
("stall, table will be imported"). Custom routing protocols (labels not in the standard list) are
woken the same way. Routing protocols then read the interface table through the registry and
install routes into the common route table (13).

### 6.6 Process-registry attributes published by `ip_dispatch` [ip_dispatch.pr.c]

`subnet` (objid), `protocol` = "ip", `address` (pointer to the interface list), `interface
information`, `multicast address list`, `radio interface list`, `module objid`, `module data`,
`instrm from ip_encap` (number), routers additionally `gateway node` = "gateway"; later
`ip route table` (pointer to the common route table) and `routing information` (static table
install hook). `ip_encap` detects a router by the presence of `gateway node` [ip_encap_v4.pr.c].

---------------------------------------------------------------------------------------------------

## 7. Process `ip_encap_v4`

### 7.1 State table [ip_encap_v4.pr.c]

| # | State | Forced? | Purpose | Transitions |
|---|---|---|---|---|
| 1 | `INIT` | no (initial) | register in process registry with `protocol` = "ip_encap"; set ICI print procs | default -> `STRM_DEMUX` |
| 4 | `STRM_DEMUX` | yes | discover all neighbour processes in the node that registered a `protocol`; for each, store (protocol id, in-stream, out-stream, supports-InetT-address). The neighbour whose protocol is "ip" is the network side; its streams become `instrm_from_network`/`outstrm_to_network` (default 0). Remember `gateway` = ip registered "gateway node". Abort the simulation if no neighbour exists | packet on network stream -> `DECAP`; any other stream -> `ENCAP` |
| 3 | `WAIT` | no | idle | FROM_TRANSPORT (stream != network stream) -> `ENCAP`; FROM_NETWORK -> `DECAP` |
| 0 | `ENCAP` | yes | build and send the IP datagram (7.2) | default -> `WAIT` |
| 2 | `DECAP` | yes | strip and deliver upward (7.3) | default -> `WAIT` |

Protocol numbers are obtained by name through the higher-layer protocol registry
[ip_higher_layer_proto_reg_sup.h]: ICMP 1, IGMP 2, IP-in-IP 4, TCP 6, IGRP 9, UDP 17, IPv6 41,
Routing ext hdr 43, RSVP 46, GRE 47, ESP 50, ICMPv6 58, "Mobile IPv6 no next header" 59,
Destination ext hdr 60, OSPF 89, EIGRP 88, PIM 103, L2TP 115,
IS-IS 124, mobility ext hdr 135, DSR 200, AODV 201, GRP 202, GTP 253, TORA 254, Mobile IP 300,
background tracer -2, unspecified -1. Custom higher-layer protocols get ids from 500 upward.

### 7.2 ENCAP rules [ip_encap_v4.pr.c]

1. Get the PDU from the interrupting stream; `data_len` = total size in bits / 8 (integer division;
   up to 7 bits are unmodelled).
2. Protocol = the protocol registered for that input stream; unknown -> simulation aborts.
3. The accompanying ICI is mandatory (abort otherwise). Read `version`; for version 4 read IPv4
   `dest_addr`/`src_addr` (invalid src -> "unspecified"); for version 6 read InetT addresses (NIL src
   -> unspecified). Read `ECN`, `connection_class`, `Type of Service`, `TTL`.
4. If destination is multicast and protocol != RSVP: read `multicast_major_port` (missing -> 0 and
   a warning log), `multicast_minor_port` (missing -> abort), `src_mac_addr`; create and install an
   `ip_rte_req_v4` ICI with those three attributes. Else if protocol is IS-IS: read `out_intf_index`
   (abort if missing), install `ip_rte_req_v4` with it, and subtract 20 bytes from `data_len`
   (IS-IS PDUs do not carry an IP header). Else if not RSVP: if the request ICI carries a valid
   `out_intf_index` (!= -50) install `ip_rte_req_v4` with it, otherwise explicitly install no ICI.
   RSVP: copy `RSVP Packet Route Info` into an `ip_rte_req_v4` ICI, install it and destroy the request
   ICI.
5. Read `vrf_index`; if != -1 set the datagram's numbered field 1000.
6. Create `ip_dgram_v4`, put the PDU in `data`, fill the header record: src/dest, connection class,
   `orig_len = frag_len = data_len`, `ttl` from ICI, protocol, tos, compression None,
   `original_size` = 160 (320 for IPv6) + current total size bits, `CE = 0`, `ECT` = ICI ECN,
   `frag = 0`. Set bulk size = `data_len * 8`. Send on the network stream (ordinary, not forced).

Note: `ident` is left 0 here; IP assigns it on arrival from the higher layer (8.2).

### 7.3 DECAP rules [ip_encap_v4.pr.c]

1. Take the datagram from the network stream, read src/dest/tos/protocol from the header record.
2. Find the output stream for the protocol; unknown protocol -> destroy the datagram and its ICI
   (trace message only, **no statistic**).
3. If this node is not a gateway and protocol is OSPF, IGRP or EIGRP -> destroy (routing packet on
   a host).
4. Otherwise extract the payload, read the `ip_rte_ind_v4` ICI record (interface address, major and
   minor port, MTU, load, speed, reliability, receiving interface index), destroy the record and
   ICI, build `inet_encap_ind` (if the higher layer supports InetT addresses) or `ip_encap_ind_v4`
   with `src_addr`, `dest_addr`, `interface_received`, `major_port_received`, `minor_port_received`,
   `Type of Service`, `congestion_experienced` = header CE, `vrf_index` if the datagram carried
   pseudo-field 1000, and for IGRP/EIGRP only `iface_mtu`, `iface_load`, `iface_speed`,
   `iface_reliability`; set `incoming_intf_index`; destroy the IP packet; install the ICI and send
   the payload on the protocol's stream.

---------------------------------------------------------------------------------------------------

## 8. Forwarding pipeline

The same arrival function is used by all processing-scheme children; it decides everything and
records the decision in the routing record, then the child models the service time, then the send
function acts on the decision [ip_rte_support.ex.c]. Order of operations in **arrival**:

1. Packet format check: `ip_dgram_v4` continues; `lac_pdu` is handed to the LACP handler; anything
   else is dropped with reason "Non IP packet received" (warning logged once).
2. Background-tracer bookkeeping (out of scope).
3. Access the header record; determine address family. Read and clear `tunnel_pkt_at_src`.
4. Source classification: the packet is "from the higher layer" if the input stream is
   `instrm_from_ip_encap` or the symbolic child stream (-1, packets injected by ICMP/background
   children); otherwise it is "from the lower layer". Higher-layer non-routing data packets get the
   source node's hop statistic handle stored in the header. Lower-layer packets: determine the
   receiving interface table index and minor port (8.1) (failure -> drop "Minor port could not be
   determined"); if the input interface is PPP, strip 56 bits (unless a tunnel re-injection).
5. IS-IS PDUs bypass IP entirely (sent/received immediately).
6. Mobile IPv6, firewall proxy acceptance (drop "Rejected at Firewall"), UMTS GTP, L2TP VPN delay
   (all out of scope).
7. Create the `ip_rte_ind_v4` ICI and routing record, store the input stream, attach to packet.
   Labeled (MPLS) packets stop here (redirect to MPLS or drop "Labeled packet received on non MPLS
   enabled node").
8. Store proxy/VPN delays, MANET protocol, load-balancer handling (drop "Load Balancer Translation
   Error").
9. Higher-layer packets: assign `ident` from the node counter if `ident == 0` (background tracers
   use -1 and are never fragmented); `processed = false`; receiving index = first loopback
   interface index; `pkt_insertion_time = now`; RSVP packets read the installed ICI; multicast
   reads major/minor port and virtual MAC from the installed ICI (or the parent-to-child memory);
   otherwise read `out_intf_index` from an installed `ip_rte_req_v4` ICI if any; MANET origin
   detection; LAN node => `force_fwd = true`; input interface name = "Local".
   Lower-layer packets: drop if receiving interface is Shutdown ("Shutdown Interface"), if the
   interface does not run the packet's IP version ("Version not active", except 6PE), if the IPv4
   interface has "No IP Address" ("No IP Address Interface"), or if the receiving aggregate member is
   down ("Shutdown Member Interface"); then, unless this is a tunnel re-injection: inbound packet
   filter ACL (drop "Dropped by Packet Filter"), PIX reverse-path/CheckPoint anti-spoof, firewall
   inbound rules, destination NAT, inbound **CAR** policing (drop "Rejected on CAR policy violation"
   and write the interface CAR drop statistics) and inbound **marking** (14.7); slot index (slot
   based: from the stream->slot array; central: 1); fill the record with receiving interface
   address, major port (= its `ip_addr_index`), index, slot, MTU, load (bps), reliability, link
   bandwidth, minor port, `pkt_insertion_time = now`, `processed = false`; trace.
10. `input_intf_name` stored. **TTL default**: if `ttl == -1` (unset) set it to 32.
11. MPLS/VRF classification (out of scope; may redirect to MPLS).
12. Policy routing: if route maps or firewall filters exist and nothing above already decided the
    route, apply the interface's `Policy Routing` route map (lower-layer packets) or the node's
    `Local Policy` (higher-layer packets); the route map may return a next hop/interface and one of
    three lookup modes: normal lookup, bypass lookup, or lookup-but-ignore-default-routes.
13. If the higher layer supplied `out_intf_index`: bypass the lookup; next hop = destination;
    broadcast flag if the destination is the broadcast address of that interface's address range.
14. Otherwise run destination resolution (9): multicast -> multicast resolver; unicast ->
    `ip_rte_datagram_dest_get` which fills next hop, output port info (interface index + minor
    port), `broadcast`, `higher_layer`, `destroy_pkt`, drop reason, source protocol of the matched
    route and (for tracers) the route entry.
15. If the lookup was bypassed, or the "no defaults" mode returned a default route or no next hop,
    use the route-map result; invalid -> drop "Dropped by Policy Routing".
16. PIX outbound filters, source NAT (out of scope); NAT failure drops.
17. MANET redirects (out of scope).
18. If resolution failed and no MANET redirect: drop with "Routing Blackhole" (unicast), "Multicast
    Packet on Broadcast Media" (multicast from below) or "Outgoing Interface Does Not Support
    Multicast" (multicast from above).
19. **Received statistics**: only now, and only for lower-layer packets, write
    `IP.Traffic Received (packets/sec)` (and Broadcast/Multicast Traffic Received by `pkt_dest_type`)
    (17.1). Hence packets dropped by steps 1-18 are not counted as received.
20. Fast-address resolution of the destination for unicast non-RSVP packets (global table).
21. If the chosen output interface is Shutdown: drop "Rejected at Shutdown Interface" (+ log).
22. Record Route option processing (10.4) when options are set, the output is a single valid
    interface and the packet is not to be destroyed.
23. Fill the record: interface type, output MTU, output link speed; for packets going down also the
    output stream and output slot (aggregate groups pick a member). Destination, next hop,
    broadcast/higher-layer/destroy flags, output interface index and sub-interface index, drop
    reason; MPLS redirects for LSP/LDP/VRF/6PE pseudo-interfaces.
24. Compression/decompression delay computation (out of scope; 0 when no compression).
25. Return "accepted"; the caller then queues the packet in the CPU buffer (12).

### 8.1 Receiving interface and minor port [ip_rte_support.ex.c]

The physical input interface index comes from the stream->interface array. If an `ip_arp_ind_v4`
ICI accompanies the packet (smart interfaces): `minor_port` and `tunnel_index` come from it and the
ICI is destroyed. Else if the physical interface has sub-interfaces: the minor port is derived from
the packet's `next_addr` (the sub-interface whose range contains it); failure -> packet dropped with
a log. Else minor port = -1 (physical). Final index = physical index + (minor_port + 1) when
sub-interfaces exist, else the physical index. Tunnel indices override (out of scope).

### 8.2 Send decision (`ip_rte_packet_send`) [ip_rte_support.ex.c]

Executed after the service time (12). If `destroy_pkt`: drop with the recorded reason. Else, in
order: Mobile-IP intercept; MANET redirect; **higher layer**: if the packet is a broadcast whose
destination is neither 255.255.255.255 nor the IPv6 all-nodes address and the output interface
index differs from the receiving interface index (a *remote directed broadcast*, RFC 919 §6), send a
copy out on the output interface (its record copy gets `higher_layer=false`, output stream/MTU/
speed of that interface) and deliver the original upward; then invoke the parent (`ip_dispatch`)
with the packet (11). **broadcast** (not for the higher layer): broadcast procedure (9.4).
**mpls_redirect**: hand to the MPLS manager. **Slot based and output slot != this slot** (and not
loopback/unspecified slot): forward to the output slot via the central CPU. Else: direct
interface forwarding (8.3).

### 8.3 Direct interface forwarding [ip_rte_support.ex.c]

For lower-layer packets not going up: `ttl -= 1`; if it reaches 0: log (ids, receiving interface
address, destination), drop with reason "Routing Loop". **No ICMP Time Exceeded is generated.**
Higher-layer packets are never decremented. Then for each output (one, or several for load-
balanced tracers): if the packet came from the higher layer and has no valid source address,
choose it (9.5); run outgoing checks: output interface Unconnected -> drop "Output Interface is
Unconnected"; outbound packet filter (transit packets only, not labeled) -> "Dropped by Packet
Filter"; CheckPoint outbound rules. Then set the header `next_addr` = chosen next hop and call
fragmentation/sending (10). Finally destroy the routing record and ICI (fragments received their
own copies as needed).

---------------------------------------------------------------------------------------------------

## 9. Destination resolution, broadcast rules, TTL, source address

### 9.1 Common pre-checks [ip_rte_support.ex.c, `ip_rte_datagram_dest_get`]

Flags start false. **Higher-layer packets**: RSVP -> use the route carried in the RSVP ICI (next
hop + interface index); destination 255.255.255.255 -> `broadcast`, output index -1 ("all
interfaces"), next hop = destination; AODV/DSR/GRP use their own next hop. **Lower-layer packets**:
RSVP on an RSVP node -> up; MANET protocol packets -> up; cache server receiving TCP/UDP -> up;
destination 255.255.255.255 -> `higher_layer` + `broadcast`, output index = input index. Then:
nodes with `gateway == false` **and** `passive_rip == false` use the host rules (9.2); everybody
else uses the gateway rules (9.3) (ICMP on a Mobile-IP node goes up first).

### 9.2 Host (non-routing node) rules

From the higher layer [`ip_rte_host_higher_layer_datagram_dest_get`]: (MANET aside) if the
destination lies in one of the node's directly connected networks: destination == own interface
address -> `higher_layer` (unless `force_fwd` on a LAN node, then next hop = destination);
destination == subnet broadcast of that range -> `broadcast`, next hop = destination; otherwise
unicast on-link, next hop = destination. IPv6 link-local -> interface 0. Else, if a default route
exists for the family -> next hop = default route address, output = its interface. Else `destroy_pkt`
with reason "No Route to Destination" (a log was already written at time 0 when no default route
was configured).

From the lower layer [`ip_rte_host_lower_layer_datagram_dest_get`]: if the destination is in a
directly connected network: own address -> up; subnet broadcast -> `broadcast` + up; any other
on-link address -> `destroy_pkt` "Dropped on a non-routing node". Not in any local network: ICMP on
a Mobile-IP node -> up; otherwise `destroy_pkt` "Dropped on a non-routing node". Hosts never
forward.

### 9.3 Gateway (and passive-RIP host) rules [`ip_rte_gateway_datagram_dest_get`]

1. Destination-based load balancing uses the packet's fast source/destination indices as hash key
   (13.3). IPv6 link-local to own interface -> up. Choose the common table or a VRF table.
2. **Recursive longest-prefix lookup** (13.3). Failure: MANET aside, a *non-gateway* (passive-RIP
   host) falls back to its default route; otherwise log "no route", `destroy_pkt` with reason
   "No route to destination".
3. Success: if the matched route's protocol is "Direct" or "Local" (13.7): handle as directly
   connected [`ip_rte_datagram_to_direct_connected_dest_handle`]: find the address range of the
   output interface containing the destination; destination == that interface address -> up (or
   next hop = destination if `force_fwd` from above on a LAN node); destination == subnet broadcast
   -> `broadcast`, next hop = destination, plus up if the packet came from below; other on-link
   address: from below on a non-gateway -> drop "Dropped on a non-routing node"; output interface
   is a loopback (misconfiguration, destination inside the loopback subnet) -> drop "Forwarding
   interface is Loopback"; else next hop = destination. Matched Null0 -> drop "Null0 next hop". LSP /
   LDP / MPLS / 6PE pseudo-interfaces -> MPLS. Otherwise next hop and output interface from the
   route; an invalid interface index -> drop "Invalid Output interface".

Note the asymmetry: a packet addressed to one of the router's own addresses is accepted through the
/32 "Local" route (13.7) even when a more specific route to that prefix exists.

### 9.4 Broadcast procedure [`inet_rte_datagram_broadcast`]

Output index -1 ("all interfaces", only for locally generated 255.255.255.255): if TTL is unset,
TTL = 1; for every interface that is not Unconnected, Loopback, Shutdown and runs the family: copy
the packet and its routing record, set the source address to that interface's address if unset,
compression (central scheme), next hop = subnet broadcast address of the interface, output
index/stream/type/speed/MTU, minor port, Record Route option processing, and run direct forwarding
(8.3) on the copy. The original is destroyed. **Any other broadcast** (subnet-directed): if the packet
was generated locally, TTL = 1; if it came from below and TTL > 2, TTL = 2 (so that after the
decrement in 8.3 a remote directed broadcast is delivered with TTL 1 and cannot be re-forwarded);
set the source address if unset and forward directly.

### 9.5 Source address selection [`ip_src_address_determine`]

For a packet from the higher layer whose source is unspecified, the source becomes the address of
the output interface (unnumbered interfaces: the address of their source interface). For a packet
delivered back to the same node without ever leaving (client and server on one host) the source is
set equal to the destination at delivery time [ip_dispatch.pr.c].

### 9.6 TTL summary

Default 32 (header unset -> 32; ICI default 32) [ip_rte_support.h, ip_encap_req_v4.ic.m].
Decremented once per transit node in direct forwarding (8.3); packets that terminate locally are
not decremented; nothing left to spend -> silent drop "Routing Loop" + simulation log.
*Implementation note*: the test is made BEFORE the decrement and with `ttl <= 1`, and `ip_encap`
refuses a TTL outside 0..255 (plus the -1 sentinel) from the higher layer. Testing `ttl == 0`
after the decrement lets a header with TTL 0 become -1, which the next hop reads as "unset" and
refills to 32, and lets anything below -1 circulate for ever (20.39). Broadcast TTL forcing per 9.4.
Echo replies are created with TTL 32 regardless of the request's TTL [ip_icmp.pr.c]. The
"Number of Hops" statistic at delivery = 32 - (ttl - 1) = 33 - ttl, i.e. it assumes an initial TTL of
32 [ip_dispatch.pr.c].

---------------------------------------------------------------------------------------------------

## 10. Fragmentation, link-header adjustment, reassembly

### 10.1 `ip_rte_pk_fragment` [ip_rte_support.ex.c]

Called per outgoing packet after the forwarding service. Steps:
1. Write `IP.Processing Delay (sec)` = now - `pkt_insertion_time` (the time the packet entered IP
   on this node).
2. Outbound CAR policing on the output interface (drop "Rejected on CAR policy violation" + CAR
   outgoing drop statistics).
3. `frag_size` = current total size in bits / 8. If `frag_size <= MTU` (and, with compression, the
   compressed size <= MTU*8) -> send as is (10.2).
4. Else if `DF` is set -> drop "Packet with DF Bit Set Required Fragmentation" (**no ICMP
   Fragmentation Needed**).
5. Else `header_size = frag_size - frag_len` (bytes; i.e. everything that is not payload: 20, or
   more with options/shim), IPv6 adds 8. `num_frags = ceil(frag_len / (MTU - header_size))` computed
   as `(data + (MTU - h) - 1) / (MTU - h)` in integer arithmetic. The payload packet is moved into a
   segmentation buffer (a re-segmentation buffer if it is already a segment). For each fragment a
   copy of the (now payload-less) datagram is made with `frag = 1`, `offset = original offset +
   bytes already emitted`; all but the last get `frag_len = MTU - h` bytes of payload and total size
   exactly `8*MTU` bits; the last gets the remainder and total size `8*(h + remainder)`; the original
   packet is destroyed after the last fragment is produced. Each fragment is sent through 10.2.
   `ident`, `orig_len`, TTL, addresses are inherited by the copies.

### 10.2 `ip_rte_frag_send`

Update per-interface load statistics only when IGRP is enabled on the node. Tunnel interfaces are
encapsulated (out of scope). Output stream -1 -> drop "Invalid output aggregate interface". Read the
interface's queuing scheme. With queuing: create an `ip_qos_info` ICI with a dynamically allocated
`next_addr`; without: reuse the module's single `ip_arp_req_v4` ICI. For **smart** interfaces set
`next_addr` = routing record next hop, `minor_port` = output sub-interface index, `src_mac_addr`
(virtual MAC or -1); without queuing install the ICI. **Sent statistics** (17.1): `IP.Traffic Sent
(packets/sec)` always; and without queuing also Multicast/Broadcast Traffic Sent by `pkt_dest_type`
(with queuing the output process writes those). Detach the routing ICI from the packet. Then:
queuing -> hand to the output process (14) with `incoming_iface`, `pkt_txtype`, `rte_map_set_info`,
`outstrm` set in the QoS ICI; cloud node -> add PPP overhead, call the cloud sender (12.3); otherwise
apply outbound marking, and for smart interfaces `op_pk_send_forced` on the output stream (so the
installed ICI is consumed immediately) else add PPP overhead and plain `op_pk_send`. Uninstall the
ICI.

### 10.3 Link-header adjustment [ip_rte_support.ex.c]

Only when the physical interface's lower layer type is PPP: +56 bits when sending, -56 bits when
receiving (one PPP header, applied to every fragment independently).

### 10.4 Record Route option [ip_rte_support.ex.c]

If the datagram carries an options structure of type Record Route (7): append the IP address of the
output interface (plus undefined MPLS label/exp) to the route list and increment its length. Done
once per hop at forwarding time (before service), per broadcast copy for all-interface broadcasts.
Used by ping to export the traversed path to a table at the first reply.

### 10.5 Reassembly [ip_frag_sup_v3.ex.c, ip_dispatch.pr.c]

Done only at delivery to the higher layer (11), never on transit routers (except tunnel/HAIPE
endpoints). If `frag_len == orig_len` the packet is not a fragment and is returned at once. Else the
payload segment is inserted into the node's single reassembly buffer (kernel SAR package, keyed by
the segment's parent packet, so `ident` uniqueness per node is what makes this correct). If a whole
payload is now complete, it is placed back into the *last arriving fragment's* datagram, whose
header gets `frag_len = orig_len`, `offset = 0`, `frag = 0`, bulk size = reassembled payload size,
and that datagram (with the last fragment's routing ICI) is delivered. Otherwise the fragment and its
ICI are destroyed and nothing is delivered. **Reassembly timeout: 120 s**, enforced by the kernel,
not by the model code: right after creating the three SAR buffers in phase-1 initialisation,
`ip_dispatch` sets the reassembly buffer's "timed flush" option to the constant
`IPC_REASSEMBLY_TIMEOUT` = 120 (seconds) [ip_dispatch.pr.c, ip_frag_sup_v3.h]. The support file
`ip_frag_sup_v3.ex.c` itself contains only insert/print helpers; the flushing is done inside the
kernel segmentation/reassembly package, which discards a partially reassembled payload (and the
segments already inserted for it) once the timeout has elapsed without completion. The reference
point of the timer (first segment of that payload inserted) is the documented behaviour of the
kernel option and is **inferred**, not readable in the model sources; no statistic and no log entry
are written by IP when a flush happens, and the datagram shells of the discarded fragments were
already destroyed at insertion time. There is no limit on concurrent reassemblies and no overlap
handling; fragment order does not matter.

---------------------------------------------------------------------------------------------------

## 11. Delivery to higher layers (`ip_dispatch_forward_packet` / `ip_rte_datagram_higher_layer_forward`) [ip_dispatch.pr.c]

A routing child that decided `higher_layer` invokes the parent with the packet. The parent: if the
packet came from one of the "special" children (ICMP, background source) it is instead passed to the
routing child for forwarding; otherwise:
1. Read header + routing record; multicast-router data packets skip reassembly.
2. If the source address is still unset, set it to the destination (loopback delivery).
3. Update **Number of Hops** statistics for data packets (not DSR, not tunnel protocols): value
   `33 - ttl`, written to the destination node's `IP.Number of Hops <--`, to the source node's
   `IP.Number of Hops -->` (through the handle stored in the header at the source) and to the
   global `IP.Number of Hops`.
4. Reassemble (10.5); stop if incomplete.
5. Ensure a routing ICI exists (create one with receiving interface 0.0.0.0 and minor port 0 for
   packets the node sent to itself).
6. Dispatch by protocol: ICMP/ICMPv6 -> ICMP demux (11.1); MANET protocols -> MANET child or drop
   with log when MANET is not enabled; IGMP with PIM-SM -> IGMP child; PIM or multicast data on a
   multicast router -> PIM/custom child (OSPF/EIGRP multicast accepted on the interface -> up to
   `ip_encap`); tunnel protocols -> tunnel decapsulation; background tracer -> ETE statistics and
   tracer processing; RSVP -> RSVP forward; **everything else**: write end-to-end delay/jitter
   statistics (17.1) when requested and the packet is not a broadcast/multicast/tracer, then
   `ip_dispatch_send_packet_up`: multicast destinations are checked against the node's group
   membership on the receiving interface and the UDP/TCP destination port (drop silently if not a
   member); send on `outstrm_to_ip_encap` (plain send; IP clouds use their latency sender).

### 11.1 ICMP demux [ip_dispatch.pr.c]

IRDP advertisement/solicitation types go to Mobile IP (or are destroyed). Otherwise the `ip_icmp`
packet's message type decides: Echo Request / Echo Reply -> put the IP packet into the parent-to-
child memory and invoke the ICMP child; Neighbor Solicit/Advertise -> destroy with a diagnostic
error (they belong to the ARP layer); Router Solicit -> on routers to the IPv6 RA child else
destroyed; Router Advertise -> on hosts to the RA child else destroyed; anything else aborts.

---------------------------------------------------------------------------------------------------

## 12. Processing-delay models

### 12.1 `ip_rte_central_cpu` [ip_rte_central_cpu.pr.c]

State table:

| # | State | Forced? | Purpose | Transitions |
|---|---|---|---|---|
| 0 | `init` | yes (initial) | – | default -> `ip_central_cpu_wait` / inits |
| 1 | `ip_central_cpu_wait` | no | wait | PROCESSING_DONE (direct invocation by a process interrupt = CPU job finished) -> `check_next` / send packet; INCOMING_PACKET (stream interrupt, or indirect invocation by the parent) and finite rate -> `check_work` / packet arrival; INCOMING_PACKET and infinite rate -> `ip_central_cpu_wait` / packet arrival (forwards immediately) |
| 2 | `check_work` | yes | – | CPU idle and buffer not empty -> `start_proc`; default -> wait |
| 3 | `start_proc` | yes | – | default -> wait / start processing |
| 4 | `check_next` | yes | – | buffer not empty -> `start_proc`; default -> wait |

Inits: take module memory; read `ip processing information` row 0: `Datagram Forwarding Rate`
(value -1 = "Efficiency Mode" => infinite rate, no buffer, log once that CPU statistics are not
recorded), `Datagram Switching Rate` (used for labeled packets), `Forwarding Rate Units`
(true = packets/second, false = bits/second), `Memory Size` (bytes). Create a buffer pool limited by
`Memory Size` bytes (unlimited packets) and the routing buffer in it (byte accounting = total
packet size in bits / 8 [oms_buffer_pk.ex.c]), registering the `IP Processor.*` statistics
(17.3). Obtain the node's shared "CPU" resource handle. Register for the stream interrupts of every
connected interface (members of aggregates individually) and of the `ip_encap` input stream, so
packets go straight to this child. Interfaces with a queuing scheme: invoke their `ip_output_iface`
with the buffer pool so it allocates its queues (second init phase).

Packet arrival: run the arrival pipeline (8); if accepted and rate infinite -> send at once; else
enqueue into the routing buffer; enqueue failure (byte limit) -> log + drop "Buffer overflow"
(counted in `IP.Traffic Dropped`).

Start processing (head of buffer): service time = `1/switching_rate` for labeled packets, else
`1/forwarding_rate` (pps) or `size_bits/forwarding_rate` (bps), plus any background-traffic delay
in front of it, plus compression/decompression + proxy + VPN delays carried in the routing record
(reset to 0 after use). The job is handed to the CPU resource manager (which may be shared with
other modules in the node; with the default "Single Processor" it just schedules the completion
after the service time) and the CPU is marked busy. Completion: dequeue head (FIFO), CPU idle,
decompress/compress, then `ip_rte_packet_send` (8.2). The routing buffer is therefore a single
FIFO shared by all interfaces; only one packet is in service at a time.

### 12.2 `ip_rte_distrib_cpu` and `ip_rte_slot` [ip_rte_distrib_cpu.pr.c, ip_rte_slot.pr.c]

`ip_rte_distrib_cpu` state table [ip_rte_distrib_cpu.pr.c]:

| # | State | Forced? | Purpose | Transitions |
|---|---|---|---|---|
| 0 | `init` | yes (initial) | – | default -> `ip_distrib_cpu_wait` / inits (below) |
| 1 | `ip_distrib_cpu_wait` | no | wait | PROCESSING_DONE (direct invocation by a **process interrupt** = the CPU resource manager reports the central service finished; same mechanism as 12.1, verified in the transition macro) -> `check_next` / send-or-forward the head packet; default (indirect invocation by the parent with a packet, or process interrupt from a slot carrying an `ip_rte_slot` ICI) -> `check` / take the new packet |
| 2 | `check` | yes | – | CPU idle **and** buffer non-empty -> `dequeue`; default -> `ip_distrib_cpu_wait` |
| 3 | `dequeue` | yes | – | default -> `ip_distrib_cpu_wait` / start processing the head packet |
| 4 | `check_next` | yes | – | buffer non-empty -> `dequeue`; default -> `ip_distrib_cpu_wait` |

Inits: same processing attributes as 12.1; read `ip slot information` (one row per slot: slot
forwarding rate/units/memory), map each physical interface (by address index) to a slot (unmapped
=> error), logical interfaces to the loopback slot, create one `ip_rte_slot` per slot that has
connected interfaces, register each interface's input stream to its slot process, QoS output
processes get their slot's memory pool, the `ip_encap` input stream is registered to the central
CPU. New packet: from the parent (indirect) -> arrival pipeline; from a slot (process interrupt
with `ip_rte_slot` ICI) -> already processed; enqueue in the central buffer (failure aborts the
simulation). Service time as 12.1. Completion: if `processed` already -> forward to output slot,
else `ip_rte_packet_send`.

`ip_rte_slot` state table [ip_rte_slot.pr.c]:

| # | State | Forced? | Purpose | Transitions |
|---|---|---|---|---|
| 0 | `init` | yes (initial) | – | default -> `ip_slot_wait` / inits (two buffers, slot rate) |
| 1 | `ip_slot_wait` | no | wait | OUT_PROCESSING_DONE (self interrupt, code 1) -> `check_next` / fragment + send on the interface; IN_PROCESSING_DONE (self interrupt, code 0) -> `check_next` / `ip_rte_packet_send` (may hand to another slot via the central CPU); OUTGOING (indirect invocation or process interrupt with a packet destined to this slot's interfaces) -> `check` / enqueue in the **outgoing** buffer; INCOMING (stream interrupt from one of the slot's interfaces) -> `check` / arrival pipeline (8) + enqueue in the **incoming** buffer (overflow -> log + drop "Buffer overflow") |
| 2 | `check` | yes | – | CPU idle **and** a packet pending in either buffer -> `do_head_q`; default -> `ip_slot_wait` |
| 3 | `do_head_q` | yes | – | default -> `ip_slot_wait` / start processing (choose buffer, schedule completion) |
| 4 | `check_next` | yes | – | pending packet -> `do_head_q`; default -> `ip_slot_wait` |

Buffer choice alternates between the incoming and outgoing buffers when both are non-empty.
Service time per slot: `1/slot_rate` (pps) or `bits/slot_rate` (bps) + background delay +
compression/proxy/VPN delays, scheduled as a self interrupt with code 0 (incoming) or 1 (outgoing).
Completion of incoming service: decompress/compress and `ip_rte_packet_send` (which forwards to
another slot through the central CPU when the output slot differs); completion of outgoing service:
fragmentation/sending on the interface (10).

### 12.3 `ip_rte_cloud` [ip_rte_cloud.pr.c]

| # | State | Forced? | Purpose | Transitions |
|---|---|---|---|---|
| 0 | `init` | yes (initial) | – | default -> `ip_cloud_wait` / inits (below) |
| 1 | `ip_cloud_wait` | no | wait | EXT_ROUTE (process interrupt code -100 with an `ip_ext_route` ICI; HAIPE only) -> `ip_cloud_wait` / route export handling; default (stream interrupt or indirect invocation with a packet) -> `ip_cloud_wait` / process the incoming packet |

Inits: register all interface streams and the `ip_encap` stream; service rate dummy 1.0; read node
attributes `Packet Discard Ratio` (percent) and `Packet Latency (secs)` (or legacy `Packet
Latency`, a distribution string; "None" = constant 0; HAIPE devices force constant 0); register
`IP.Packet Latency (sec)`; keep an array of "port busy until" times per output stream. Incoming:
with probability `discard/100` (uniform(100) < ratio) drop "Cloud discard"; else arrival pipeline
then immediately `ip_rte_packet_send` (no CPU service). Sending on a port: `trans_delay =
bits/speed`; `latency = max(0, sample)`; if `now + latency < port_busy_until` then `latency =
port_busy_until - now` (strict FIFO per output port); `port_busy_until = now + latency +
trans_delay`; write `IP.Packet Latency (sec)` = latency; for smart interfaces create an
`ip_arp_req_v4` ICI (next hop; multicast uses the group address) and send the packet with
`op_pk_send_delayed (pkt, outstrm, latency)` (verified at the end of the cloud send function).

### 12.4 `ip_observer` [ip_observer.pr.c, ip_observer.h]

| # | State | Forced? | Purpose | Transitions |
|---|---|---|---|---|
| 1 | `init` | yes (initial) | take the shared module memory, own module id and node id | default -> `obsrv` |
| 0 | `obsrv` | no | on every interrupt: if its type is FAIL or RECOVER call the fail/recovery handler (13.9); other interrupt types are ignored | default -> `obsrv` |

The handler translates the kernel FAIL/RECOVER interrupt (which names the failed object) into
codes -9001 (link fail), -9002 (link recover), -9003 (node fail), -9004 (node recover)
[ip_observer.h: limit -9000, lower limit -9010] and delivers that code as a **forced remote
interrupt** (`op_intrpt_force_remote`, i.e. executed immediately, not scheduled) to every client
module registered for the matching key (this node's name, "Any", "Any_Node"/"Any_Link"): the IP
root itself (whose FAIL_REC transition in 6.1 matches exactly this code window) and the routing
protocols/MPLS that registered as clients [ip_observer.pr.c, 13.9]. A link event that is not
attached to a local interface is ignored.

---------------------------------------------------------------------------------------------------

## 13. Common route table (FIB)

### 13.1 Structure [ip_cmn_rte_table.h]

One table per node (plus one per VRF): a Patricia tree per address family keyed by prefix; each
tree entry points to a route entry {destination prefix, source routing process id (protocol << 32 |
process/AS number), insertion time, flags (used to resolve a default route; used to resolve a
default network; used to resolve a static route's next hop; candidate default; don't display),
pointer to the originating protocol's own route object, **administrative distance**, **next-hop
list**, **backup list**}. A next hop = {address, insertion time, metric, port info (interface table
index + minor port, or MPLS info), keys of the destination-hash cache}. A backup = {protocol id,
admin distance, source object}. Table-wide: `usage_threshold` (Multipath Routes Threshold; -1 =
unlimited; the table is created with threshold **1** so that passive-RIP hosts, which never read
the router attribute, use a single next hop, and routers then overwrite it from the attribute
[ip_cmn_rte_table.ex.c]), `load_type` (0 packet-based, 1 destination-based), entry count, six update statistic
handles (17.4), last update time, convergence handle, `gateway_of_last_resort`,
`best_default_route`, lists of resolved and unresolved default routes, destination-source hash
cache for destination-based load balancing.

Protocol ids [ip_cmn_rte_table.h]: Directly Connected 0, OSPF 1, RIP 2, IGRP 3, BGP 4, EIGRP 5,
IS-IS 6, Static 7, External EIGRP 8, IBGP 9, Default 10, RIPng 11, TORA 12, AODV 13, OLSR 14,
Mobile IP 15, LDP 16, Custom 17, Local 18, HAIPE 19; custom protocols from 100. Default
redistribution metrics: RIP 0, IGRP 1e9, EIGRP 1e9, BGP 0, OSPF 100 (external type 2 by default).
Directly connected admin weight 0; static route metric 0 at parse time (1 when re-installed from a
backup) [ip_rte_table_v4.ex.c].

### 13.2 Insertion rules (`Inet_Cmn_Rte_Table_Entry_Add_Options`) [ip_cmn_rte_table.ex.c]

Prefix validity and port-info verification (the next hop must be on a local network unless the
"indirect next hop" option is given; the port info is corrected to the interface containing the
next hop). IPv4 default routes (/0) in the main table go to the default-route handler (13.5).
Standard protocols: look up the exact prefix in the tree ("keep existing" mode):
- no entry: create entry with this protocol/admin distance, one next hop; count++; statistics
  Route Additions, Total Updates, Size written (not for "Local" routes); redistribute as ADD;
  re-check unresolved default/static routes.
- entry exists with the **same admin distance and same protocol**: add another next hop (equal-
  cost/unequal-cost multipath), update source object, redistribute UPDATE; refresh default
  network if flagged.
- existing entry has **worse (larger)** admin distance: push the existing (protocol, distance,
  object) onto the backup list (unless it was poisoned to infinity by a delete), replace the entry
  with the new route, redistribute UPDATE with the removed protocol.
- existing entry has **better (smaller or equal with different protocol)** admin distance: put the
  new route into the backup list; if the current entry is directly connected, still redistribute.
Custom protocols: insert only if no entry exists. Every change stamps `last_update_time` (used for
convergence and for cache invalidation).

Deletion [ip_cmn_rte_table.ex.c, verified in the delete functions]: `Route_Delete(prefix, proto)`
(a protocol has no route left to the prefix) and `Entry_Delete(prefix, next_hop, proto)` (one next hop
disappears). Both route IPv4 /0 prefixes of the main table to the default-route handler (13.5). If
the entry's owner is a *different* protocol, `Route_Delete` only removes `proto` from the backup list
and `Entry_Delete` is a silent success (nothing changes). Owner deletes a next hop: the hop is
removed, statistics `Number of Next Hop Updates` and `Total Number of Updates` are written, the
last-update time is stamped; if hops remain, an UPDATE is redistributed; if it was the last hop the
whole entry is removed. Whole-entry removal: the entry's admin distance is set to infinity and, if
the backup list is non-empty, the head backup entry is popped, the owning protocol's "routing
information" registry record is looked up (OSPF/EIGRP by AS number; Static through the IP module's own
record) and that protocol's **install procedure** is called for the prefix, which re-adds the route
through the normal add path (so it gets the backup protocol's current metric and distance; static
routes are re-installed with metric 1). RIP/IGRP/EIGRP/custom backups need the destination to be a
known classful network (fast-address convertible) or IS-IS/EIGRP, otherwise nothing is re-installed.
Missing registry record -> recoverable simulation error, entry simply disappears. With no backup the
entry is deleted, `Number of Route Deletions`, `Total Number of Updates` and `Size` are written and a
WITHDRAW is redistributed. Default-network flags trigger a default-network re-evaluation.

### 13.3 Lookup [ip_cmn_rte_table.ex.c]

`ip_cmn_route_table_ptree_lookup`: longest-prefix match in the Patricia tree; no match -> IPv4 uses
`gateway_of_last_resort` (may be NIL), IPv6 has none. `inet_cmn_rte_table_lookup_cache`: with
destination-based load balancing and valid fast addresses, consult the (source, destination,
recursion depth) hash cache; entries older than the table's last update are re-validated; else do
the tree lookup and pick a next hop. **Next-hop pick** among the first `min(threshold, n)` next hops:
one hop -> it; several -> choose randomly with probability proportional to `1/metric` (uniform draw
over the sum of reciprocals) — so equal metrics give uniform per-packet (or per-flow with
destination-based) spreading. Return next hop (routes over tunnels with invalid next hop return the
destination itself), port info and source protocol. **Recursive lookup**: repeat the lookup on the
next hop until the port info is a real interface (directly connected); a loop (next hop seen before)
or a lookup index above 14 (i.e. the 16th resolution step; at most 15 steps are allowed) -> log
"invalid routing table" and fail. When the route entry itself is
requested (tracers), a multi-next-hop entry is returned only if all hops are directly connected.

### 13.4 Static routes [ip_rte_table_v4.ex.c, ip_cmn_rte_table.ex.c]

Rows of `Static Routing Table` (routers; MANET hosts): columns `Destination Address`,
`Subnet Mask` ("Class Based" = natural mask of the address), `Next Hop` (address, interface name,
or Null0), `Administrative Weight`, `VRF Name` (IPv4), `Prefix Length` (IPv6). Invalid/multicast
destinations, invalid masks or next hops are skipped. Null0 -> pseudo-interface -10. A /0 static
route is inserted directly as a default route. Otherwise the next hop must be resolvable by a
**non-default** route already in the table; if so the route is added (protocol Static, metric 0,
the configured admin weight) and the route to the next hop is flagged "resolves a static route";
if not it is kept in an unresolved list and re-checked whenever a new route is added. Unnumbered or
invalid next hops are accepted without resolution. The static table publishes an install procedure
so that it can re-install a static route when a better protocol's route disappears.

### 13.5 Default routes and gateway of last resort [ip_cmn_rte_table.ex.c, ip_dispatch.pr.c]

Hosts: attribute `Default Route` ("Auto Assigned" = not configured): invalid strings log an error;
with auto addressing and no configured value, pick the first gateway interface found on any of the
host's subnets (multi-homed hosts get a warning; several candidates -> info log); the default route
must be directly connected, otherwise it is ignored with a log. Stored as address + interface index
in module data (not in the route table). Routers: /0 routes from any protocol go into a resolved or
unresolved default list; the **gateway of last resort** is the best of the resolved default routes
by: (1) lower admin distance; (2) between a default-network route and a 0/0 route prefer the lower
metric, (3) then the 0/0 route; (4) between two default networks the numerically lower prefix;
(5) two 0/0 routes with equal distance are equivalent. Routers also support "Default Network(s)"
(classful network that resolves to a default) and the `Default Gateway` attribute is explicitly
unsupported (warning). A candidate may carry several next hops: a protocol that announces two
equal-cost gateways installs them one by one and both stay, so the gateway of last resort is
chosen among them by the same `1/metric` weighting as any other multipath entry.
**Not implemented here**: the classful "Default Network(s)" attribute, and with it the tie-breaks
(2) to (4), which only ever compare a default network with a 0/0 route. See deviation 20.33.

### 13.6 Directly connected and local routes [ip_dispatch.pr.c]

At start (and on link recovery), for every non-shutdown interface whose link is not failed, with an
IPv4 address, not unnumbered: for the primary and each secondary address add route {prefix of the
address range, next hop = interface address, port = that interface, metric 0, protocol Directly
Connected, admin distance 0} (MANET interfaces insert /32 instead) and, if the mask is not /32, also
a host route {address/32, protocol Local, admin 0} that is hidden from table output on non-Juniper
nodes and never redistributed. On link failure the same routes are deleted. Shutdown interfaces
contribute nothing.

### 13.7 Redistribution hooks

Routing protocols install a redistribution matrix (source process -> target processes with metric
and optional route map); the table sends ADD/WITHDRAW/UPDATE messages to the target protocol
processes as **process interrupts with code -100** carrying an `ip_ext_route` ICI [ip_cmn_rte_table.h,
ip_rte_cloud.pr.c]. Out of scope for the first implementation but the interrupt contract is fixed.

### 13.8 Route table statistics [ip_cmn_rte_table.ex.c]

Written on changes: `Route Table.Number of Route Additions`, `Route Table.Number of Route Deletions`,
`Route Table.Number of Next Hop Updates`, `Route Table.Total Number of Updates`,
`Route Table.Size (number of entries)`, `Route Table.Time Between Updates (sec)`.
**Correction (fifth pass):** the entry counter is incremented for *every* entry, `Local` /32
routes included; what a `Local` route suppresses is only the three statistic WRITES on the ADD
path (`Number of Route Additions`, `Total Number of Updates`, `Size`). The delete path has no
such gate at all, so removing a `Local` route does write `Number of Route Deletions`,
`Total Number of Updates` and the new `Size`. A router with four /24 interfaces therefore reports
a `Size` of 8, not 4 [ip_cmn_rte_table.ex.c, `++(route_table->num_entries)` outside the
`proto_type != IPC_DYN_RTE_LOCAL` guard, and the unguarded `--(route_table->num_entries)` with
its three writes on the delete path]. See deviation 20.34. Convergence statistics are handled by the shared convergence package (reported under
the IP forwarding table family, e.g. `IP.Network Convergence Duration (sec)`).

### 13.9 Failure and recovery [ip_dispatch.pr.c, ip_observer.h]

`ip_observer` receives FAIL/RECOVER interrupts and calls back the IP root with codes: link fail
-9001, link recover -9002, node fail -9003, node recover -9004, together with the interface index of
the local interface attached to the failed link. Link fail: `link_status = 0`, delete directly
connected and local routes of the physical interface and all its sub-interfaces; link recover:
`link_status = 1`, re-insert them. Node recovery flushes all input streams (packets queued while the
node was down are destroyed). MPLS and other children are notified through the same mechanism.
Routing protocols are notified separately by the observer (they register as clients).

---------------------------------------------------------------------------------------------------

## 14. Output queuing and QoS

### 14.1 `ip_output_iface` state table [ip_output_iface.pr.c]

| # | State | Forced? | Purpose | Transitions |
|---|---|---|---|---|
| 1 | `init` | yes (initial) | – | default -> `init2` / `do_init`: read shared memory, interface index, create the ARP ICI, register the dequeue-schedule hook |
| 2 | `init2` | no | wait for the routing child to pass the memory pool | default -> `idle` / `allocate_buffers` |
| 0 | `idle` | no | wait | RECEIVE_PACKET (indirect invocation with a packet) -> `idle` / enqueue; CREATE/MODIFY/DELETE_RSVP_QUEUE, ADD/DELETE_RSVP_SENDER (indirect invocations with an RSVP request) -> `idle` / RSVP actions |

`allocate_buffers`: processing rate = link data rate x `reserved_bandwidth` fraction for
"Relative" bandwidth type (unconnected interface => 1 Mbps with a log) or the absolute value; create
the queue-management object with that service rate; RSVP with CQ/WFQ registers
`IP Interface.RSVP Allocated Bandwidth` / `... Buffer`.

`enqueue_packet`: classify (14.2; MPLS packets use the PHB classifier), run the queue-management
enqueue (14.3). Dropped -> write `IP.Traffic Dropped (packets/sec)` local and global, log once,
destroy ICI and packet. Queued and processor idle -> extract immediately: service completion time
= now + `bits / service_rate`, mark busy, schedule a procedure interrupt at that time, and
**send the packet now** (`output_iface_packet_send`). The scheduled completion (`extract_and_send`)
dequeues the next packet (14.4), schedules its completion and sends it. So the output process
models the transmission time by pacing departures, while the physical transmitter below still adds
its own transmission delay (the packet is sent at the *start* of its service).

`output_iface_packet_send`: read `pkt_txtype`, `incoming_iface`, `next_addr`, `outstrm` from the
QoS ICI; outbound marking; smart interface -> fill `ip_arp_req_v4` {next_addr, minor_port} and
install it; destroy the QoS ICI; write Multicast/Broadcast Traffic Sent for those types (unicast
nothing extra; `IP.Traffic Sent` was already written in 10.2); PPP overhead; `op_pk_send_forced`.

### 14.2 Classification [ip_qos_support.ex.c]

Packet info = {ToS byte, protocol, source/destination address, source/destination port (from the
TCP/UDP header inside), incoming interface, ECN bits, size, loss priority, forwarding class,
policer}. The classification list of the profile is scanned from the **last** entry to the first;
the first matching criterion decides the queue. Criteria kinds: class map (match on class name set
by marking, or on all/any of its properties), global-config classifier (ToS, protocol, address
ranges, ports, interface), single property (property/operator/value: ACL, DSCP, precedence, protocol,
TCP/UDP/any port, source/destination prefix, packet size, incoming interface, "any IP packet",
forwarding class). No match -> the profile's `Default Queue`. FIFO always uses queue 0.
ToS classes used by the built-in profiles are the 8 precedence values 0,32,...,224 ("Best Effort",
"Background", "Standard", "Excellent Effort", "Streaming Multimedia", "Interactive Multimedia",
"Interactive Voice", "Reserved") [oms_qm.h]; DSCP EF = 184.

### 14.3 Enqueue test (`ip_qos_packet_enqueue_test`) [ip_qos_support.ex.c]

The occupancy every one of these checks reads is the **node's** buffer pool, not this interface's
own backlog: there is one pool per node (created by `ip_rte_central_cpu` from `Memory Size` and
handed to every `ip_output_iface`), shared by the forwarding memory buffer and the QoS queues of
all interfaces, and the checks compare the POOL's bytes and packets with the PER-INTERFACE limits
[ip_rte_central_cpu.pr.c `oms_buffer_bgutil_pool_create`, ip_output_iface.pr.c
`op_pro_argmem_access`, ip_qos_support.ex.c `oms_buffer_pool_num_packets_get` /
`oms_buffer_pool_num_bytes_get`]. Only the per-queue packet count of check 5 is per queue
(`oms_buffer_num_packets_get` on the queue's own buffer handle). See correction 20.36.

In order: (1) if `pool_bytes + packet_bytes > max_buffer_size` -> drop (buffer overflow),
where `max_buffer_size` is the interface attribute **`Buffer Size`** in bytes (1,000,000 for a
sub-interface) and **not** the hold queue; see the correction in 14.3a and 20.30; (2) OSPF/IGRP/EIGRP packets are accepted
without further checks; (3) LLQ queues (pool type LLQ, positive rate, scheme WFQ/MDRR/DWRR): if the
interface is congested (pool bytes > threshold x capacity; threshold from simulation attribute
`Interface Buffer Congestion Threshold`, default 0.8) apply the token bucket (rate = queue weight in
bytes/s, bucket = `Burst Size` bytes; permit if tokens > packet bytes) else accept; (4) RSVP queues:
per-queue limit in bytes; (5) otherwise: drop if `packets_in_the_pool >= Aggregate Queue
Limit` **and** `packets_in_this_queue >= this queue's limit` (so a per-queue limit only bites once
the aggregate limit is reached); else if (W)RED is enabled compute RED (14.6). Average queue size is
updated on every arrival before the test when RED is on.

**Correction (CE marking):** when the queue's `CE Marking` flag is set, a packet RED selected for
a drop is **never dropped** — the drop decision is cleared first and only then is the ECN bit
looked at, so an ECT-marked datagram gets `CE = 1` and a datagram **without** ECT is enqueued
unmarked and unpoliced. RFC 3168 §6.1.2 requires dropping a non-ECT packet in exactly that
situation, so a queue with CE marking enabled applies no congestion control at all to non-ECN
traffic. Verified in the `red_drop_status && ce_marking` branch and its `else if
(red_drop_status == OPC_TRUE)` sibling in `ip_qos_support.ex.c`; the earlier text described only
the ECT case. See 20.24.

### 14.3a Buffer limits: `Buffer Size` versus `Hold Queue Capacity` (correction)

Third-pass error, found while implementing: the earlier text treated the interface's byte
capacity and its hold queue as one attribute. They are two, and they have different units
[ip_qos_support.ex.c `ip_qos_iface_info_create`, `ip_qos_fifo_profile_get`,
`ip_qos_wfq_profile_get`, `ip_qos_attributes_create`, `ip_qos_packet_enqueue_test`]:

| Attribute | Unit | Where it bites |
|---|---|---|
| `Buffer Size` (per interface; a sub-interface is fixed at 1,000,000) | bytes | enqueue check 1, and the LLQ congestion test `bytes > threshold x Buffer Size` |
| `Hold Queue Capacity` (compound; only its `Outbound` row is read, the `Inbound` one never is) | **packets** | the aggregate and per-queue packet limits of enqueue check 5 |

A negative `Outbound` value means "inherit the buffer pool's limit" (`OmsC_Buffer_Parent_Limit`),
which the profile code then resolves per scheme:

- **FIFO**: the outbound hold queue capacity becomes *both* the aggregate limit
  (`max_total_no_buf_pkts`) and the single queue's `max_size`; when it is unset the queue's limit
  is **500**, not the 100 the "FIFO Profile" row of 14.8 carries (the profile value is overwritten).
- **class-based WFQ / DWFQ**: the aggregate limit is `min(Aggregate Queue Limit, hold queue
  capacity)`, with the profile's value used when the hold queue is unset. Per-queue limits come
  from the profile rows.

Acceptance test 24 is corrected accordingly: the attribute that makes the third 1000-byte
datagram overflow is `Buffer Size`, and a `Hold Queue Capacity` of 1 packet makes the third
datagram overflow on the packet count instead.

### 14.4 Scheduling algorithms [oms_qm.ex.c]

**WFQ bookkeeping (fifth pass).** Two pool-wide quantities are kept incrementally and are easy
to get wrong by recomputing them. (a) `total_active_weight` counts a queue as active while its
packet is being served even though its backlog is empty: a queue's weight is added on the
enqueue that takes its backlog from 0 to 1 *and* only when it is not the queue in service, and is
subtracted on the service completion of its packet, and only if nothing is left in it. The
virtual-clock advance `V += dt * W_total / W_active` uses the value from BEFORE the arrival being
stamped. (b) `last_virtual_time` is raised to the finish time of a packet on that packet's
SERVICE COMPLETION, not when it is extracted; the extract only caches the finish time as the
queue's `previous_finish_time` [oms_qm.ex.c `Oms_Qm_Wfq_Pkt_Deq_Complete`,
`Oms_Qm_Wfq_Vars_Update_Enq`, `Oms_Qm_Wfq_Vars_Update_Deq`].

All schedulers are work-conserving and pick the next queue when the previous service completes;
service time of the chosen head packet = `bits / service_rate`; queuing delay statistic =
dequeue time - arrival time (arrival time stamped in the QoS ICI at enqueue). When all queues
empty, the processor becomes idle and all scheduler state (WFQ virtual clock and finish times, CQ
byte counter, WRR counters, deficits) is reset.

- **FIFO**: single queue 0.
- **PQ (Priority Queuing)**: queues carry a priority label; a priority->queue map is built so that
  index k is the queue with the k-th highest priority; the scheduler scans from highest to lowest
  and takes the first non-empty queue (strict priority).
- **CQ (Custom Queuing)**: round robin over queues with a per-queue `byte count`; stay on the
  current queue while its served bytes in this turn < byte count and it is non-empty; otherwise
  move to the next non-empty queue (cyclically) and reset the byte counter. Byte counter increases
  by packet bytes (bits/8) at each dequeue.
- **WFQ (Class-based, flow-based)**: per queue weight `w_i`; pool `total_weight = sum w_i`,
  `total_active_weight` = sum of weights of queues that are non-empty or in service. Virtual time
  `V` advances on each enqueue while the processor is busy: `V += (now - last_event_time) *
  total_weight / total_active_weight`; the packet's virtual arrival time is stored in its ICI (0 if
  the processor was idle, and all pool state is re-initialised). Head-of-queue finish time `F_i =
  max(VAT, previous_finish_i) + bits / service_rate / (w_i / total_weight)`; the queue with the
  smallest finish time is served; on dequeue `previous_finish_i = F_i`; on completion `V = max(V,
  previous_finish_i)` and the queue's weight leaves `total_active_weight` if it became empty.
  Weights given as "Absolute" bandwidth are converted to percentages of the interface rate;
  "Remaining" queues share `100 - sum(other weights)` equally (minimum 1).
- **RR**: next non-empty queue cyclically. **WRR**: each queue has a counter initialised to its
  weight; serve the next non-empty queue with counter > 0, decrement on dequeue; when all non-empty
  queues have counter 0 (or the pool's counter sum reaches 0) reset all counters to the weights.
- **MWRR / MDRR / DWRR** (deficit schemes): per-queue `deficit` initialised to the weight; stay on
  the current queue while deficit > 0 (MWRR/MDRR) or deficit >= head packet bytes (DWRR) and it is
  non-empty; otherwise move cyclically to the next non-empty queue, adding its weight to the
  deficit; MWRR decrements by `bytes/53` (cells), MDRR by bytes, DWRR by bytes only if the deficit
  covers them. For MDRR/DWRR a percentage weight is converted to a byte quantum `MTU + 512 *
  percent`. An emptied queue's deficit is reset to its weight.
- **LLQ**: a strict-priority pool above the normal pool: the main pool uses PQ over two sub-pools
  (LLQ sub-pool, priority 1; normal sub-pool, priority 0); the LLQ sub-pool is served whenever it is
  non-empty; its rate limit is enforced by the token bucket at enqueue time (14.3).

### 14.5 Statistics written by the queuing package [ip_output_iface.pr.c, oms_qm.ex.c]

Per queue, registered lazily the first time a queue is used, as dimensioned local statistics under
group `IP Interface` with renamed labels `"<scheme> <stat name> <interface> Q<label>[ (Default
Queue)| (Low Latency Queue)| (Default and Low Latency Queue)]"`: `Buffer Usage (packets)`,
`Buffer Usage (bytes)`, `Queuing Delay` (sec), `Queuing Delay Deviation (sec)`, `Traffic Dropped
(packets/sec)`, `Traffic Dropped (bits/sec)`, `Traffic Sent (packets/sec)`, `Traffic Sent (bits/sec)`,
`Traffic Received (packets/sec)`, `Traffic Received (bits/sec)`, `RED Average Queue Size` (RED or
WRED only).

### 14.6 RED / WRED [oms_qm.ex.c]

Parameters per queue (from `RED/WRED Profiles`): `Exponential Weighting Constant` n, per match
value (precedence, DSCP or discard class) `Minimum Threshold`, `Maximum Threshold`,
`Mark Probability Denominator`. Average queue size (in packets) on each arrival: `w = 2^-n`; if the
queue is empty `avg = (1-w)^m * avg` with `m = (now - idle_start) / 0.001` (0.001 s is the assumed
small-packet transmission time), else `avg = (1-w) avg + w q`. *Implementation note*: `m` is
taken as the whole number of 1 ms intervals and `(1-w)^m` is raised by repeated multiplication.
`std::pow` with a fractional exponent is not correctly rounded and need not agree between libm
builds, and this value decides whether a packet is dropped, which CONTRACT.md requires to be
reproducible. See deviation 20.38. Choose the class whose match value
equals the packet's precedence (`tos/32`), DSCP (`tos`) or discard class (`(tos & 24) >> 3`); no
match -> the Best-Effort class if present, else never drop. Legacy WRED (`red_status` = WRED) raises
the minimum threshold to `min + (max - min) * precedence / 7`. If `min <= avg < max`: `p = (avg - min) / (max - min) / denominator`, draw `u` uniform on [0,1) and
drop when `u <= p` (one draw per tested packet); `avg >= max`: drop; `avg < min`: keep. For legacy
WRED the precedence is `tos / 32` in integer arithmetic and the shifted minimum is also computed in
integer arithmetic (`min + (max - min) * prec / 7`, truncating).
Idle start time is recorded when a queue's processor goes idle.

### 14.7 CAR policing and marking [ip_qos_support.ex.c, ip_qos_attr_def_support.ex.c]

Per interface, inbound and/or outbound, a CAR profile = list of classes of service, each {match
criteria, `Average Rate` (**bits/s**), `Conform Burst Size` (**bits**), `Excess Burst Size`
(**bits**; a negative value is normalised to the conform burst where the attributes are read, and
a negative `Average Rate` abandons the profile), actions for
conform/exceed: Transmit / Drop / Continue, optional set DSCP or set precedence}. Token bucket per
class (state = {tokens, last_update, actual_debt, compounded_debt}): on each matching packet
`tokens += rate * (now - last_update)`, `last_update = now`; if `actual_debt > 0` the new tokens repay
the debt first (`tokens >= debt`: `tokens -= debt`, `debt = 0`; else `debt -= tokens`, `tokens = 0`);
then cap `tokens` at `normal_burst`. If `packet_bits < tokens` (strict) -> conform, `tokens -=
bits`. Else attempt to borrow: `extended = excess_burst - normal_burst`; `actual' = actual_debt +
bits - tokens`; `compounded' = compounded_debt + actual'`; if `actual' > extended` **or**
`compounded' > extended` -> **exceed**, `compounded_debt = 0` (tokens and actual_debt unchanged);
else -> conform with `tokens = 0`, `actual_debt = actual'`, `compounded_debt += actual'`.
Initial state: `tokens = 0`, `last_update = 0` [ip_dispatch.pr.c]; `actual_debt` and
`compounded_debt` are **not initialised** in OPNET (the record comes from a plain allocation), and
the comparison value `compounded'` is accumulated into an uninitialised local, so the real product's
borrowing behaviour is undefined (in practice: whatever the allocator returns, usually 0). Our
implementation fixes the obvious intent: both debts start at 0 and `compounded'` is computed as
written above. Because the bucket starts empty, the very first packet of a class can only pass by
borrowing; the bucket only fills with elapsed time. Apply the action's set-property (DSCP replaces the ToS byte; precedence replaces the
top 3 bits), Drop returns "drop", Transmit returns "keep", Continue tries the next class. Inbound
CAR runs in the arrival pipeline (8, step 9) before routing; outbound CAR runs in fragmentation
(10.1) on the whole datagram. Marking (traffic policies) sets DSCP/precedence/queue/forwarding
class on matching packets inbound (arrival) and outbound (before sending). **Correction (fifth pass): the policer meters in BITS.** The packet size it is handed comes from
`ip_qos_pk_info_get`, which returns `op_pk_total_size_get` with no division, i.e. a bit count, and
the limiter consumes it unconverted in the bucket comparison, the bucket decrement and the debt
arithmetic. The contrast is deliberate in the same file: the output-queue enqueue test divides by
8 on purpose. So `All Traffic Limit` polices at 2 Mbit/s, and a 1500-byte datagram costs 12,000
tokens, not 1,500 [ip_qos_support.ex.c `ip_qos_pk_info_get`, `Ip_Qos_Car_Policy_Limit`].

Built-in CAR profiles when no QoS config node exists: "All Traffic Limit" (all IP, 2,000,000
bits/s, bursts 1,000,000 / 2,000,000 bits, conform transmit) and "HTTP Traffic Limit" (any port
80, 1,000,000 bits/s, same bursts, conform -> set precedence Excellent Effort (3) and transmit,
exceed -> drop). **These numbers are the real model's evident intent, not observable behaviour**:
the registration function writes them into a by-value copy of the profile's class-of-service
structure and never back into the profile, so the two built-in profiles are registered with an
uninitialised class of service [ip_qos_attr_def_support.ex.c
`ip_rte_car_profiles_defaults_register`] -- the same class of defect this section already records
for `potential_compounded_debt`. This implementation uses the intended values; see deviation
20.37.

### 14.8 Default queuing profiles (no "QoS Attribute Config" node) [ip_qos_attr_def_support.ex.c]

All defaults use aggregate limit 500 packets. "ToS Based" (registered for WFQ, PQ and CQ): 8 queues
i=0..7, classification ToS = precedence i (value 32*i), weight `10*(i+1)`, byte count `2000*(i+1)`,
queue limit 500, no RED, default queue 0. "Protocol Based": 4 queues {IGRP w10, OSPF w10, UDP w50,
TCP w100}, byte count 5000, limit 500. "Port Based": 9 queues matching source or destination port
{23, 20, 25, 80, 102, 105, 101, 100, 104}, weight 1, byte count 5000, limit 500. "FIFO Profile": 1
queue, weight 1, byte count 5000, queue limit 100.

---------------------------------------------------------------------------------------------------

## 15. ICMP (`ip_icmp`)

### 15.1 State table [ip_icmp.pr.c]

| # | State | Forced? | Purpose | Transitions |
|---|---|---|---|---|
| 0 | `init` | yes (initial) | once per simulation register higher-layer protocols "icmp" (1) and "icmpv6" (58) and the timeout log; read this node's ping demands (15.2); schedule the first request of every valid specification (self interrupt at its start time, code = specification index) | default -> `wait` |
| 1 | `wait` | no | – ; on wake: if invoked by the parent (indirect invocation) take the IP packet from the parent-to-child memory, extract the `ip_icmp` and `ip_icmp_echo` packets and read `type`; else it is a self interrupt | ECHO_REQUEST_GEN (self interrupt) -> `request_gen`; ECHO_REQUEST_RCVD (type 8) -> `request_rcvd`; ECHO_REPLY_RCVD (type 0) -> `reply_received` |
| 3 | `request_gen` | yes | build and send a request (15.3) | default -> `wait` |
| 2 | `request_rcvd` | yes | turn the request into a reply and schedule its hand-over to IP (15.4) | default -> `wait` |
| 4 | `reply_received` | yes | statistics (15.5), destroy packets | default -> `wait` |

### 15.2 Ping traffic specification [ip_icmp.pr.c, ip_attribute_definer.pr.m, ip_attr_def_support.ex.c]

Ping traffic is configured as **demand objects** from a source node to a destination node that
have a `Ping Pattern` attribute (`op_topo_assoc_count (node, OUT, OPC_OBJTYPE_DEMAND_FLOW)`;
the comments in `ip_icmp.pr.c` that speak of a model attribute "Ping Traffic" are stale and no
such attribute exists); both ends must have `IP Routing Parameters` or `IP Host
Parameters`. Per demand: `Start Time` (distribution string), `Type of Service` (int), `Ping Pattern`
(name looked up in the attribute database "IP Ping Parameters"; unknown -> specification ignored
with a log), `Destination IP Address` ("0.0.0.0" = resolve the destination node's address at send
time; an explicit address not belonging to the destination node gives a warning but is used),
`Source IP Address` ("0.0.0.0" = let IP choose), `Repetition Configuration` {`Maximum Repetition
Count` (-1 unlimited), `Inter-repetition Time` (distribution)}. A pattern (`IP Ping Parameters`
rows, `Details`) = {`Interval` s, `Packet Size` bytes (default 64; symbols 64/128/1024), `Count`
(default 5; "Unlimited" = -1), `Timeout` s (default 20), `Record Route` (default disabled),
`IP Version` (default IPv4)}; built-in rows: "Default", "Record Route", "Default (IPv6)",
"Record Route (IPv6)". When no "IP Attribute Config" node is present in the network (no process
registered with `protocol` = "ip_attribute_object"), the IP support code registers a fallback
pattern "Default" = {interval 1 s, 64 bytes, count 5, timeout 20 s, no record route}
[ip_attr_def_support.ex.c] — **but under the database category "IP Ping Information", whereas the
ICMP process looks patterns up under the category "IP Ping Parameters"** (the name of the config
node's attribute, which is the key the attribute definer uses) [ip_icmp.pr.c,
ip_attribute_definer.pr.m]. The two keys never meet, so in OPNET 14.5 a ping demand in a network
without an "IP Attribute Config" node is always ignored with the "unknown pattern" log; ping only
works when the config node exists. See 20.20 for our decision. Specifications whose IP version is
not active on the node are ignored. At most 32 specifications per node get statistics.

Scheduling: first request at `start_time` (session 1, request 1). After each request: if count is
unlimited or `sent < count`, schedule the next request at `now + interval`; else if repetitions
remain (unlimited or `sessions < max`), start a new session at `now + inter-repetition sample`
with the request counter reset. Sessions are sequential, never overlapping.

### 15.3 Request construction [ip_icmp.pr.c]

`ip_icmp_echo` with type 8, `identifier` = specification index, `sequence number` = running
counter (then incremented), `source module objid` = this ip module's id, bulk size = 8 x packet size.
Wrapped in `ip_icmp` (message type Echo Request) and in `ip_dgram_v4` with: destination = configured
or resolved address, source = configured or unspecified, connection class 0, protocol 1 (58 for
IPv6), `orig_len = frag_len = packet_size + 8`, `original_size` = current total size, `frag = 0`,
`tos` from the demand, compression None, options = Record Route structure when enabled. TTL is left
unset (-1) and becomes 32 in IP. Write `IP.Ping Requests Sent (packets)` += 1 (impulse). Start the
**timeout timer only for the first request of a specification** (procedure interrupt at `now +
timeout`; it writes an error log entry "echo request ... failed to receive a response" and nothing
else; the timer is cancelled when a reply arrives). Then put the packet into the parent-to-child
memory with this child's process id and invoke IP synchronously (the routing child receives it with
input stream -1).

### 15.4 Reply [ip_icmp.pr.c]

At the destination, the request's IP datagram is reused: destroy its routing ICI, swap source and
destination (and their fast indices), connection class 0, `frag_len = orig_len`, `original_size =
160 + 8*orig_len`, `frag = 0`, compression None, **TTL = 32**; ICMP message type -> Echo Reply,
echo `type` = 0 (identifier and sequence number echoed unchanged). The hand-over to IP is scheduled
as a procedure interrupt at the current time (so the reply is a new event, not a nested
invocation). Note: the reply is created even when the request was addressed to a broadcast address
(verified: `ip_icmp.pr.c` contains no broadcast/multicast test at all, so every delivered request is
answered).

### 15.5 Reply reception and statistics [ip_icmp.pr.c]

`identifier` selects the specification. If `source module objid` is neither -1 nor this module,
the reply was misdelivered (duplicate addresses): log and ignore. Else `rtt = now - creation time
of the echo packet`; if `rtt > timeout` nothing is written (treated as lost); else write
`IP.Ping Replies Received (packets)` += 1 and `IP.Ping Response Time (sec)` = rtt (dimension =
specification index). With Record Route, the first reply's recorded path is exported to a table.
Cancel the timeout timer. Destroy echo, ICMP and IP packets (and the routing ICI).

Statistics are local and dimensioned per specification, annotated
`"<source_node> <--> <dest_node> Ping Response Time (sec)"`,
`"<source_node> --> <dest_node> Ping Replies Sent (packets)"` (sic, for requests sent) and
`"<source_node> <-- <dest_node> Ping Replies Received (packets)"` (dots in node names replaced by
underscores).

### 15.6 What ICMP does **not** do

No Destination Unreachable, Time Exceeded, Parameter Problem, Redirect, Source Quench or
Fragmentation Needed messages are ever generated (the destination-unreachable structure and a
288-bit size constant exist in the packet support code, but a grep over the **entire** standard model
library shows the destination-unreachable allocator is referenced only by the copy helper inside
`ip_icmp_pk_support.ex.c`, and no Time Exceeded message type is even defined in `ip_icmp_pk.h`;
verified, not inferred). No ICMP checksum. Requests that are dropped are
only visible through `IP.Traffic Dropped` and the (first-request-only) timeout log.

---------------------------------------------------------------------------------------------------

## 16. Attribute tables

Defaults come from `ip_dispatch.pr.m` (process model), overridden in node models where noted.

### 16.1 Module-level attributes of `ip` [ip_dispatch.pr.m]

| Attribute | Type | Default | Meaning |
|---|---|---|---|
| `gateway` (GUI: IP Gateway Function) | toggle | Enabled on routers, Disabled on hosts | enables routing: use the common route table, forward transit traffic, run routing protocols |
| `ip router parameters` (IP Routing Parameters) | compound | see 16.2 | router addressing/forwarding |
| `ip host parameters` (IP Host Parameters) | compound | see 16.3 | host addressing/forwarding |
| `ip processing information` (IP Processing Information) | compound | see 16.4 | CPU model |
| `ip qos parameters` (IP QoS Parameters) | compound | None | per-interface QoS (16.5) |
| `ip multicast information` | compound | Not Configured | `Multicast Routing` (toggle), `Multicast Routing Protocol` (PIM-SM / custom), `Start Time` |
| `ipv6 parameters` | compound | None | out of scope |
| `ip slot information` (Slot Information) | compound | NOT USED | per-slot forwarding rate/units/memory for slot-based processing |
| `Router OS Version` / vendor | node self-description | Not Set | vendor-specific behaviours (Juniper displays local routes) |

### 16.2 `ip router parameters` [ip_dispatch.pr.m, ip_dispatch.pr.c]

| Sub-attribute | Default | Meaning |
|---|---|---|
| `Router ID` | Auto Assigned | OSPF/BGP router id; auto = computed from interface addresses |
| `Autonomous System Number` | Auto Assigned | auto = allocated 1..65535 |
| `Interface Information` | one row per physical interface | columns in 16.2a |
| `Loopback Interfaces` | one row "Loopback" | logical interfaces |
| `Tunnel Interfaces`, `Aggregate Interfaces`, `VLAN Interfaces` | None | out of scope |
| `Static Routing Table` | None | rows `Destination Address` (Specify...), `Subnet Mask` (Class Based), `Next Hop` (Specify...), `Administrative Weight`, `VRF Name` |
| `Default Network(s)` | none | classful default networks |
| `Default Gateway` | – | **not supported** (warning if set) |
| `Load Balancing Options` | Destination-Based | or Packet-Based (13.3) |
| `Multipath Routes Threshold` | Unlimited (-1) | max next hops used per destination |
| `Administrative Weights` | per protocol defaults (own table) | admin distance per protocol/instance |
| `Extended ACL Configuration`, `Standard ACL Configuration`, `Prefix Filter Configuration`, `Route Map Configuration`, `Firewall Filter Configuration`, `Local Policy` | None | ACLs / policy routing |
| `IP Routing Table Export` etc. | Disabled | table export to the OT file |

16.2a `Interface Information` row columns [ip_dispatch.pr.m]: `Name` (N/A, read-only, e.g. IF0);
`Status` (Active | Shutdown); `Operational Status` (Infer | Up | Down); `Address` (Auto Assigned |
dotted | Unnumbered | No IP Address); `Subnet Mask` (Auto Assigned | Class A/B/C natural | dotted);
`Secondary Address Information` (Not Used); `Subinterface Information` (None; rows with the same
columns plus `Same as Parent` choices); `MTU` bytes (default **Ethernet**; symbol map Ethernet 1500,
FDDI 4470, ATM 4470, IP 1500, Token Ring 4464, Frame Relay 1500, WLAN 2304, TDMA 2304; minimum 20);
`Protocol MTUs` (per protocol, Not Configured); `Metric Information` {`Bandwidth` kbps (Link
Bandwidth), `Delay` 10*usec (Default), `Reliability` 255, `Load` 255}; `Routing Protocol(s)` (None |
RIP | IGRP | OSPF | BGP | EIGRP | IS-IS | RIPng, multi-select); `Compression Information` (None |
Default TCP/IP Header Compression | Default Per-Interface Compression | Default Per-Virtual Circuit
Compression); `QoS Information` (None; see 16.5); `Layer 2 Mappings`; `Packet Filter`; `Policy Routing`
(None); `Routing Instance` (None); `Description`; `Interface Speed` (unconnected/aggregate).

### 16.3 `ip host parameters` [ip_dispatch.pr.m]

`Interface Information` rows: `Name` IF0, `Address` (Auto Assigned | No IP Address | dotted),
`Subnet Mask` (Auto Assigned | class masks), `MTU` (Ethernet = 1500 default), `Compression
Information` (None), `IPv6 Parameters` (None), `QoS Information` (None, node model); `Passive RIP
Routing` (Disabled); `Default Route` (Auto Assigned); `Static Routing Table` (None; MANET only);
`Multicast Mode`; `IPv6 Default Route`; `V6 Static Routing Table`.

### 16.4 `ip processing information` [ip_dispatch.pr.m, ethernet4_slip8_gtwy_adv.nd.m]

| Sub-attribute | Default | Values | Meaning |
|---|---|---|---|
| `Processing Scheme` | Central Processing | Central Processing (0), Slot Based Processing | one CPU + one queue vs. per-slot CPUs |
| `Datagram Forwarding Rate` | 100,000 (process model); **50,000** in `ethernet4_slip8_gtwy_adv` | 5,000; 50,000; 100,000; Infinity (= Efficiency Mode, value -1) | service rate of the forwarding CPU in `Forwarding Rate Units` |
| `Forwarding Rate Units` | packets/second | packets/second, bits/second | |
| `Datagram Switching Rate` | 500,000 pps | 100,000; 250,000; 500,000 | used only for labeled (MPLS) packets |
| `Memory Size` | 16 MB (16,777,216 bytes) | 8/16/32/64/128/256 MB | byte capacity of the forwarding buffer; overflow drops |
| `Backplane Transfer Rate` | Not Used | 1 Gbps, 1.066 Gbps | slot-to-slot transfer (slot based) |

### 16.5 `ip qos parameters` and QoS config [ip_qos_support.ex.c, QoS Attribute Config.nd.m]

Per interface rows (`Interface Information`, `Subinterface Information`): `QoS Scheme` {`Type`
(FIFO | Priority Queuing | Custom Queuing | WFQ | MWRR/MDRR/DWRR ...), `Name` (profile)},
`Buffer Size` (bytes, default 1 MByte; fixed at 1,000,000 for a sub-interface),
`Hold Queue Capacity` (a compound with `Inbound` and `Outbound` rows in **packets**, of which
only `Outbound` is ever read; default "N/A", and a negative value inherits the buffer pool's
limit -- see 14.3a and deviation 20.30), `Reserved Bandwidth Type` (Relative | Absolute, default
Relative), `Maximum Reserved Bandwidth` (a **percentage** of the link bandwidth when Relative,
absolute bits/s when Absolute; default "N/A" on the interface row and "75 %" on the QoS row, and
"N/A" means the whole link bandwidth), `Outbound`/inbound `Traffic Policies`, `Policer Details`
(in/out CAR) [ip_qos_support.ex.c `ip_qos_iface_info_create`, ip_output_iface.pr.c]. The network-wide "QoS Attribute Config" node defines `FIFO Profiles`, `Priority
Queuing Profiles` (`Default Queue`, `Configuration` rows: `Queue Priority`, `Queue Limit`, `Match
Info`), `Custom Queuing Profiles` (`Queue Number`, `Number of Bytes Allowed`, `Queue Limit`, `Match
Info`), `WFQ/DWFQ Profiles` -> `Class-based WFQ Profiles` / `Class-based DWFQ Profiles` (`Name`,
`Aggregate Queue Limit`, `Class Configuration` rows: `Relative Bandwidth`/`Bandwidth Type` +
`Bandwidth Value`, `Queue Limit`, `Priority` (LLQ flag), `Burst Size`), `MWRR / MDRR / DWRR
Profiles` (`Queue Configuration` rows: `Bandwidth Type`, `Bandwidth Value`, `Queue Limit Type`,
`Queue Limit Value`, `Priority`), `RED/WRED Profiles` (`Match Property`, `Exponential Weighting
Constant`, rows `Match Value`, `Minimum Threshold`, `Maximum Threshold`, `Mark Probability
Denominator`), `CAR Profiles`/`Policer Profiles`, `Traffic Classes`, `Traffic Policies`, `RSVP
Profiles`, `RSVP Flow Specification`. Default rows: Standard Schemes / Default (14.8, 14.7).

### 16.6 "IP Attribute Config" node [IP Attribute Config.nd.m, ip_attr_def_support.ex.c]

`IP Compression Information` (Standard Compression Schemes: "None" {exponential(0.5) ratio,
compression delay 6e-9 s/bit, decompression 2e-9}, "Default TCP/IP Header Compression"
{constant 0.25, 6e-7, 2e-7}, "Default Per-Interface Compression", "Default Per-Virtual Circuit
Compression" {exponential(0.5), 6e-9, 2e-9}); `IP Ping Parameters` (15.2); `IP Multicast RP
Information`; `IP Route Table Export` (Disabled).

### 16.7 Simulation (global) attributes [ip_dispatch.pr.m, ip_qos_support.ex.c]

| Attribute | Default | Meaning |
|---|---|---|
| `IP Interface Addressing Mode` | Auto Addressed | Auto Addressed, Auto Addressed/Export, Manually Addressed, Manually Addressed/Export |
| `IP Dynamic Routing Protocol` | Default | network-wide override of interface routing protocol (RIP/IGRP/EIGRP/OSPF/IS-IS/CUSTOM/AODV/OLSR) |
| `IP Routing Table Export/Import` | Not Used | Export (run protocols, write tables to `<project-scenario>.ot`) or Import (do not run protocols; read tables) |
| `IP Routing Table Source` | Flow Analysis | for Import: Flow Analysis file vs. previous DES |
| `Routing Activity Idle Timer` | 20 s (choices 20/50/100/200/500) | idle time that declares convergence |
| `Interface Buffer Congestion Threshold` | 0.8 (code default when absent; 0.1..1.0 or Apply Always) | LLQ policing trigger |
| `IPv6 Interface Address Export` | Disabled | |
| `IP Version Preference` | IPv6 | which family dual-stack conversations use |
| `IPv6 Configuration` | Consider | Consider / Ignore IPv6 attributes |

---------------------------------------------------------------------------------------------------

## 17. Statistics tables

Convention for rate statistics: a sample of value 1.0 (or the bit count) is written at the event
time immediately followed by a sample 0.0, so that the OPNET "sum/time" collection modes yield
packets/sec or bits/sec; counting statistics are then computed by the collector (sum over bucket).

### 17.1 `IP` group (registered by `ip_dispatch`) [ip_dispatch.pr.c, ip_rte_support.ex.c]

| Name | Scope | Unit/value | Written when |
|---|---|---|---|
| `IP.Traffic Sent (packets/sec)` | local | 1 per fragment | every fragment handed down (10.2); plus background traffic |
| `IP.Multicast Traffic Sent (packets/sec)`, `IP.Broadcast Traffic Sent (packets/sec)` | local | 1 | by destination type, in 10.2 (no queuing) or in the output process |
| `IP.Traffic Received (packets/sec)` | local | 1 | lower-layer packet accepted by the arrival pipeline (after filters/CAR, before service) |
| `IP.Multicast Traffic Received (packets/sec)`, `IP.Broadcast Traffic Received (packets/sec)` | local | 1 | same, by type |
| `IP.Traffic Dropped (packets/sec)` | local **and** global | 1 | every discard of an `ip_dgram_v4` (any reason, incl. buffer overflow and QoS drops) |
| `IP.Multicast Traffic Dropped (packets/sec)`, `IP.Multicast Traffic Dropped (bits/sec)` | local | | multicast drops |
| `IP.Processing Delay (sec)` | local | now - insertion time | at fragmentation of each outgoing datagram (per node transit time incl. queue wait and CPU service) |
| `IP.Number of Hops -->` | local (source) | 33 - TTL | at delivery of a data packet, written to the source node's statistic |
| `IP.Number of Hops <--` | local (destination) | 33 - TTL | at delivery |
| `IP.Number of Hops` | global | 33 - TTL | at delivery |
| `IP.End-to-end Delay (sec)` | local, dimensioned per flow "src --> dest" (dimension 0 is used as presence probe; max flows = dimension - 1) | now - packet creation time | at delivery of unicast, non-broadcast, non-tracer packets going to the higher layer |
| `IP.End-to-end Delay Variation (sec)` | local, dimensioned per flow | deviation of the sample from the running mean of that flow | same |
| `IP.Background Traffic Delay (sec)` (global), `IP.Background Traffic Delay <-- (sec)` (local) | | tracer packets | out of scope |
| `IP.Packet Latency (sec)` | local, cloud nodes | the sampled latency actually applied | per packet sent by an IP cloud |
| `IP.Ping Requests Sent (packets)`, `IP.Ping Replies Received (packets)`, `IP.Ping Response Time (sec)` | local, dimensioned per ping specification | count / rtt | 15.3, 15.5 |
| `IP.Network Convergence Duration (sec)` and the convergence family | | | convergence package |

### 17.2 `IP Interface` group [ip_dispatch.pr.c, ip_output_iface.pr.c]

`IP Interface.CAR Incoming Traffic Dropped (packets/sec)` / `(bits/sec)` and `IP Interface.CAR
Outgoing Traffic Dropped (packets/sec)` / `(bits/sec)` (dimensioned per CAR interface, annotated with
the interface name; written as impulses on CAR drops); the per-queue statistics of 14.5;
`IP Interface.RSVP Allocated Bandwidth` (bytes/sec), `IP Interface.RSVP Allocated Buffer` (bytes).

### 17.3 `IP Processor` group (central/distributed CPU buffer) [ip_rte_central_cpu.pr.c]

`IP Processor.Forwarding Memory Overflows`, `IP Processor.Forwarding Memory Free Size (bytes)`,
`IP Processor.Forwarding Memory Queue Size (bytes)`, `IP Processor.Forwarding Memory Queue Size
(packets)`, `IP Processor.Forwarding Memory Queue Size (incoming bytes)`, `IP Processor.Forwarding
Memory Queue Size (incoming packets)`, `IP Processor.Forwarding Memory Queuing Delay` — maintained by
the buffer package on enqueue/dequeue; not recorded in Efficiency Mode.

### 17.4 `Route Table` group: see 13.8.

---------------------------------------------------------------------------------------------------

## 18. Timers, constants and formulas (summary)

| Item | Value / formula | Source |
|---|---|---|
| IPv4 header | 20 bytes = 160 bits; IPv6 40 bytes; IPv6 fragment header 8 bytes | ip_dgram_sup.h |
| Options structure | 320 bits when set (record route) | ip_dgram_v4.pk.m |
| PPP overhead | 56 bits per datagram/fragment on PPP interfaces | ip_rte_v4.h |
| Default TTL | 32 (unset header or ICI default) | ip_rte_support.h, ip_encap_req_v4.ic.m |
| Hop count statistic | 33 - TTL at delivery | ip_dispatch.pr.c |
| Broadcast TTL | locally generated: 1; remote directed broadcast: min(TTL, 2) before decrement | ip_rte_support.ex.c |
| Datagram identification | per-node counter initialised to **1** and assigned with a post-increment, so the first datagram of a node carries `ident = 1`; assigned to packets entering from the higher layer with `ident == 0` | ip_dispatch.pr.c (initialisation), ip_rte_support.ex.c (assignment) |
| Fragment count | `ceil(payload_bytes / (MTU - header_bytes))`; each but last exactly MTU bytes | ip_rte_support.ex.c |
| Reassembly | at destination only; kernel timed flush of incomplete payloads after 120 s (`IPC_REASSEMBLY_TIMEOUT`, set on the buffer by `ip_dispatch`) | ip_dispatch.pr.c, ip_frag_sup_v3.h |
| CPU service time | pps: `1/rate`; bps: `bits/rate`; labeled: `1/switching_rate`; + extra delays | ip_rte_central_cpu.pr.c |
| CPU buffer | `Memory Size` bytes (default 16 MiB), FIFO, byte accounting `bits/8` | ip_rte_central_cpu.pr.c, oms_buffer_pk.ex.c |
| Efficiency Mode | forwarding rate -1: no buffer, zero delay | ip_rte_central_cpu.pr.c |
| Cloud latency | `max(0, sample)`, per-port FIFO: `max(latency, busy_until - now)`; `busy_until = now + latency + bits/speed` | ip_rte_cloud.pr.c |
| Cloud discard | drop if uniform(0,100) < Packet Discard Ratio | ip_rte_cloud.pr.c |
| Output queue service | `bits / (link_rate * Maximum Reserved Bandwidth / 100)` (Relative) or `bits / Maximum Reserved Bandwidth` (Absolute); "N/A" = the whole link rate; no rate at all -> 1 Mbps with a log | ip_output_iface.pr.c, ip_qos_support.ex.c |
| WFQ | `V += dt * W_total / W_active` with the pre-arrival `W_active` (a queue counts as active while its packet is in service); `F_i = max(VAT, F_prev_i) + bits / R / (w_i / W_total)`; min F wins; `V` is raised to a packet's `F` on its service completion, not at its extract (14.4) | oms_qm.ex.c |
| CQ | serve queue while `bytes_served < byte_count`; cyclic | oms_qm.ex.c |
| MDRR/DWRR quantum | `MTU + 512 * percent` bytes | ip_qos_support.ex.c |
| MWRR | deficit -= bytes/53 | oms_qm.ex.c |
| RED | `w = 2^-n`; `avg = (1-w) avg + w q`; empty: `avg *= (1-w)^(idle/0.001)`; `p = (avg-min)/(max-min)/D`; WRED min shift `(max-min) * prec/7` | oms_qm.ex.c |
| LLQ bucket | `tokens += rate_bytes_per_s * dt`, cap burst, permit if tokens > bytes; congestion when buffer bytes > 0.8 x capacity | ip_qos_support.ex.c |
| CAR | token bucket in **bits** with normal/excess burst and debt (14.7) | ip_qos_support.ex.c |
| Ping defaults | interval 1 s, 64 bytes (+8 header), count 5, timeout 20 s (config node "Default" row; the no-config-node fallback is registered under an unread key, 15.2) | ip_attr_def_support.ex.c, ip_attribute_definer.pr.m |
| Ping stats dimension | 32 specifications max | ip_icmp.pr.c |
| Multicast start | max(sample, 5 s) | ip_dispatch.pr.c |
| Recursive lookup limit | 15 iterations / loop detection | ip_cmn_rte_table.ex.c |
| Next-hop choice | weight `1/metric` per hop, among first `min(threshold, n)` | ip_cmn_rte_table.ex.c |
| Admin distance | directly connected 0, local 0, static = configured weight; lower wins; equal distance + same protocol = multipath | ip_cmn_rte_table.ex.c, ip_dispatch.pr.c |
| Interrupt codes | routing protocol wake-up: remote code 0 (operate) / 1 (import); redistribution: process code -100; fail/rec from observer to its clients (IP root included): forced remote code -9001..-9004 (window -9010 < code < -9000; the constant -99 in `ip_dispatch` is unused); DHCP dynamic assignment: remote code -10000; CPU service completion: process interrupt (resource manager); slot service completion: self interrupt code 0 (incoming) / 1 (outgoing) | ip_dispatch.pr.c, ip_cmn_rte_table.h, ip_observer.h, ip_dynamic_assignments.h, ip_rte_slot.pr.c |

---------------------------------------------------------------------------------------------------

## 19. Interactions with neighbouring layers

- **Transport/routing protocol -> IP**: packet on the protocol's stream into `ip_encap` with an
  installed `ip_encap_req_v4`/`inet_encap_req` ICI (5). `ip_encap` -> `ip`: datagram on
  `ip_encap_to_ip`, optionally with `ip_rte_req_v4` installed (multicast ports, IS-IS/explicit output
  interface, RSVP route).
- **IP -> transport**: payload on `ip_encap_to_<proto>` with `ip_encap_ind_v4`/`inet_encap_ind`
  installed; the IP datagram was carrying an `ip_rte_ind_v4` ICI on `ip_to_ip_encap`.
- **IP -> ARP/MAC**: datagram on the interface output stream; smart interfaces get `ip_arp_req_v4`
  installed and the packet is sent *forced* (ICI consumed synchronously); dumb (PPP/SLIP) interfaces
  get no ICI and +56 bits. **ARP -> IP**: datagram with optional `ip_arp_ind_v4` (minor port, tunnel
  index).
- **IP <-> routing protocols**: wake-up remote interrupt (code 0/1) after the interface table exists;
  protocols read `ip route table`, `address`, `interface information`, `module data` via the process
  registry; they insert routes with the common-table API (prefix, next hop, port info, metric,
  protocol id, admin distance); redistribution arrives as process interrupts (code -100) with
  `ip_ext_route`; failure/recovery of local links/node is relayed by `ip_observer` to registered
  clients.
- **Applications -> IP**: multicast group join/leave and RSVP requests arrive as remote interrupts
  with ICIs (MCAST_RSVP_VPN transition) — out of scope.
- **Children -> IP root**: synchronous `op_pro_invoke` of the root with the packet (routing children
  deliver to higher layers; ICMP/background sources inject packets through the parent-to-child
  memory with their process id). Root -> routing child: `op_pro_invoke` with the packet as argument
  (input stream -1).
- **Kernel services relied upon**: packet bulk size, encapsulated packet fields, ICI attach/install,
  segmentation/reassembly buffers, process registry, topology queries for streams, procedure
  interrupts (scheduled callbacks), remote and process interrupts, FAIL/RECOVER interrupt steering,
  dimensioned statistics with annotation/rename, distributions (uniform for RED/cloud/load-balance,
  attribute-string distributions for ping/cloud latency).

---------------------------------------------------------------------------------------------------

## 20. Known simplifications and deviations from the RFCs

1. **No ICMP error messages** (RFC 792/1812 require Time Exceeded, Destination Unreachable,
   Fragmentation Needed): TTL expiry, no-route, DF-too-big and filtering are silent drops counted in
   `IP.Traffic Dropped` with a textual drop reason and a simulation-log entry. Only Echo Request/
   Reply exist.
2. **Default TTL 32** (RFC 1700 recommends 64); the hop-count statistic hard-codes 32.
3. **No header checksum, IHL, total length, flags/offset bit layout**; header size is a constant 20
   bytes (RFC 791 permits 20–60). Options are a 320-bit placeholder only when Record Route is used
   (the real option is 3 + 4n bytes); the recorded route is a simulation structure, not wire bytes.
4. **Fragment offset is in bytes**, not 8-byte units; fragment payloads are not forced to multiples
   of 8 bytes; "more fragments" is implied by `frag_len != orig_len`. Reassembly keys on the kernel
   segment-buffer parent, i.e. effectively (node-unique `ident`, source) rather than the RFC 791
   tuple; the reassembly timeout is a fixed 120 s kernel flush (RFC 791 recommends an initial
   timer of 15 s and tying it to the TTL; RFC 1122 §3.3.2 requires a value between 60 and 120 s, so
   120 s sits at the permitted maximum) with no ICMP Time Exceeded (code 1) on expiry, no overlap
   handling, unlimited reassembly state; reassembly happens only at the final destination (and
   tunnel endpoints).
5. **DF** is honoured by dropping; MTU is per interface, no path-MTU discovery.
6. **Hosts never forward** and accept only packets to their own addresses or the subnet broadcast
   (RFC 1122 conform), but a host with no default route simply drops off-link traffic; a multi-homed
   host auto-selects one gateway at time 0 (no redirects).
7. **Broadcast**: 255.255.255.255 from an application is sent on *all* active non-loopback
   interfaces (RFC 919/922 say one network); directed subnet broadcasts are forwarded by routers
   (RFC 2644 recommends dropping by default); TTL forced to 1/2.
8. **Forwarding decision happens before the processing delay**, so the route table state at arrival
   time is used, and received statistics are counted before service.
9. **One FIFO forwarding buffer per node** with byte capacity; a single CPU; no per-interface input
   queues (unless slot based). Routing-protocol packets are not prioritised in the CPU buffer, only in
   QoS output queues (they bypass per-queue limits).
10. **ToS**: the whole byte is carried; classification uses precedence (top 3 bits), the 3 ToS bits
    (bits 2–4) or the full DSCP; RED matches precedence = tos/32, discard class = (tos & 24) >> 3.
    ECN (ECT/CE) is modelled as two separate flags on the header record.
11. **Output queuing paces by sending at service start**, so the physical transmitter also adds a
    transmission delay; interface service rate = link rate x reserved fraction (not the full link
    rate unless configured). WFQ is the virtual-finish-time variant with virtual time advanced only
    while busy; CQ/WRR/deficit schemes are per the formulas above; RED's idle correction uses a fixed
    1 ms "small packet time".
12. **Load balancing**: per packet or per (src,dst) flow, randomised proportional to 1/metric, not
    round robin.
13. **Equal-admin-distance routes from different protocols are not multipath**; the second protocol
    is a backup. Static routes need a non-default route to their next hop.
14. **ARP/MAC addressing**: IP never carries a MAC; smart interfaces receive the next-hop IP in an
    ICI; dumb interfaces get nothing.
15. **IP cloud**: no routing CPU; latency distribution + per-port FIFO + random discard.
16. Unknown protocol numbers at `ip_encap` are dropped without a statistic.
17. **CAR debt state is uninitialised in OPNET** (14.7); we define it as 0. Conformance uses a strict
    `bytes < tokens` test and the bucket starts empty, so a class's first packets always borrow.
18. **Ping**: only the first request of a specification arms a timeout; late replies are silently
    uncounted (no statistic), there is no per-request loss statistic, and at most 32 specifications
    per node are measured.
19. **Reassembly keeps the last fragment's header** (receiving interface, ToS, TTL of the last
    arriving fragment), not the first fragment's, as RFC 791 would suggest.
20. **Ping without an "IP Attribute Config" node is dead in OPNET** because the fallback pattern is
    registered under a key the ICMP process never reads (15.2). Like the CAR debt (17), we implement
    the evident intent: the fallback "Default" pattern is registered under the key the ICMP process
    reads, so a ping demand referencing "Default" works without a config node. Flagged as a
    deviation; a strict-compatibility switch may re-enable the OPNET behaviour (demand ignored +
    log).
21. **Failure/recovery signalling is immediate**: the observer's forced remote interrupts run the
    clients' handlers synchronously inside the FAIL/RECOVER event, so connected/local routes vanish
    (or reappear) at the exact failure time, before any packet event scheduled at the same time.

22. **CE marking disables RED for non-ECN traffic** (14.3, correction): with `CE Marking` on, a
    datagram selected for a RED drop is never dropped; only an ECT-marked one is marked. RFC 3168
    §6.1.2 asks for a drop. We reproduce OPNET.
23. **Implementation mapping of the datagram** (our build, not OPNET): OPNET keeps the modelled
    IPv4 header in one 160-bit structure field and the payload in a `data` packet field. Our
    packet module has no structure fields, so the header fields are named fields of the format
    `ip_dgram_v4` and the payload is the *encapsulated* packet; the datagram's own size is set
    explicitly to 160 bits (+320 with the record-route option), so the total size is
    `160 [+320] + payload` exactly as tests 1, 13 and 30 require. A fragment's payload is an
    `ip_frag_segment` packet whose own size is the fragment's payload bits and which carries the
    original payload in a field, so reassembly can restore the payload with its identity and
    creation time (OPNET uses the kernel segmentation/reassembly buffers, whose `op_sar_*` KPs
    our process engine does not provide yet).
24. **Routing records are handles, not pointers** (our build): the `ip_rte_ind_v4` ICI carries a
    generation-tagged index into a per-module slab instead of a C pointer, because a pointer value
    must never influence a result (CONTRACT.md determinism rules).
25. **Link failure without link objects** (our build): our process engine has no link object a
    failure could be attached to, so an interface's -9001/-9002 event is injected as a remote
    interrupt whose code carries the interface index (`ip::iface_event_code`). Two places stand in
    for the missing link: a receiving interface whose link is down drops what arrives on it, and a
    datagram handed to an interface whose link is down is destroyed at the transmission point,
    after `IP.Traffic Sent` has counted it and with no drop statistic -- which is what the real
    link's transmission pipeline does. Route resolution deliberately does NOT consult the link
    state (`ip_rte_intf_link_is_failed` is defined but used nowhere in the standard models, and
    `link_status` is read only where the connected routes are inserted), so a static route whose
    next hop sits on a failed interface keeps its resolved port and its traffic is lost in the
    link rather than refused by the lookup. Node failure and recovery use the engine's own FAIL/RECOVER interrupts and the
    -9003/-9004 codes. `ip_observer` is folded into `ip_dispatch`, because our engine delivers a
    module's interrupts to its root process and a child cannot register for them.
26. **`IP.Number of Hops -->` is not written** (our build): OPNET writes the *source* node's
    statistic from the destination node, through a handle carried in the datagram header. That is
    a write into another module's statistic, which a partitioned run either refuses or races on,
    so the sample set would depend on the partition count — forbidden by CONTRACT.md. The
    statistic is registered but stays empty; the destination-local `IP.Number of Hops <--` and the
    global `IP.Number of Hops` carry the same values. Acceptance test 5's clause about the
    source's statistic is therefore not reproduced.
27. **The indication values travel in the ICI** (our build): OPNET leaves the `ip_rte_ind_v4` ICI
    on a delivered datagram and lets `ip_encap` follow its pointer into the IP module's memory.
    A neighbouring module may not do that in a partitioned run, so `ip_dispatch` copies the
    indication values (receiving interface address, major/minor port, interface index, MTU, load,
    speed, reliability, ToS, CE) into an `ip_encap_ind_v4` ICI before sending the datagram up.
28. **Delivery to the higher layer is a call, not an invocation** (our build): OPNET's routing
    child invokes the root process with the packet. Our engine refuses a nested invocation of a
    process that is already running, and the root *is* running — the stream interrupt that
    brought the packet in was delivered to it. The delivery work is therefore a free function the
    routing child calls in the same event, with the same statistics and the same event count.
29. **An optional `DF` attribute on `ip_encap_req_v4`** (our build): no standard OPNET transport
    can ask for "do not fragment", so the model's DF handling is unreachable from above. We add
    the attribute (default 0) so that the behaviour of 10.1 step 4 is reachable and testable.
30. **`Buffer Size` versus `Hold Queue Capacity`** (14.3a, correction): the byte limit of the
    enqueue test is `Buffer Size`; the hold queue is a packet limit, and for FIFO it sets both the
    aggregate and the per-queue limit (default 500, not the profile's 100).
31. **Out of scope in this implementation**: the Slot Based processing scheme
    (`ip_rte_distrib_cpu` / `ip_rte_slot`, 12.2), the IP cloud (`ip_rte_cloud`, 12.3), multicast,
    MPLS, VRF, NAT, firewall and ACL/policy routing, compression delays, IPv6, tunnels and
    background traffic. A multicast datagram is dropped with "Routing Blackhole"; the other
    features are simply absent. Acceptance tests 18, 19 and the multicast clauses of 10 and 14
    are not reproduced.
32. **Attribute-layout and engine mappings** (our build): the QoS columns live in the
    `Interface Information` rows rather than a separate `ip qos parameters` compound (both are per
    interface); a queue's classification criteria and RED rows are compact strings in one column
    instead of further nested compounds; ping demands are rows of a module attribute
    `Ping Traffic`, because our process engine has no demand-flow objects; an interface's streams
    may be given explicitly in its row as well as discovered from the stream's `ip addr index`
    attribute; and `ip_output_iface`'s `init2` state is forced, because there is no memory pool to
    wait for (our interface configuration is complete at initialisation).

33. **Classful "Default Network(s)" are not implemented** (our build): a default candidate is
    always a 0/0 route, so the gateway-of-last-resort tie-breaks (2) "between a default network
    and a 0/0 route prefer the lower metric", (3) "then the 0/0 route" and (4) "between two
    default networks the numerically lower prefix" of 13.5 are unreachable and the corresponding
    comparison is not written. Rules (1) lower administrative distance and (5) "equal 0/0 routes
    are equivalent, the first one keeps the gateway" are implemented. Nothing parses the routers'
    `Default Network(s)` attribute.
34. **`Route Table.Size` counts every entry** (13.8, correction): the entry counter is
    unconditional and only the ADD-path writes are suppressed for a hidden `Local` route;
    deletions always write. `Fib::size()` reports that number, so it includes the `Local` /32
    routes and the default candidates.
35. **The pending static routes are an index, and the re-check is flat** (our build): routes
    whose next hop is not resolvable yet are kept in a multimap keyed by that next hop's address,
    so inserting a prefix only re-checks the routes that prefix can resolve, and the re-check
    runs as one loop over a work queue instead of calling back into `Fib::add`. OPNET re-walks
    its pending list; a chain of N recursive static routes cost N stack frames and O(N^2) work
    here, which overflowed the stack at 20,000 links. Observably identical, bounded in stack and
    near-linear in time.
36. **One buffer pool per node** (14.3, correction): the output-queue enqueue checks read the
    node's shared pool (forwarding memory plus every interface's queues) and compare it with the
    per-interface `Buffer Size` and the profile's aggregate packet limit. Measuring one
    interface's own backlog, as the earlier text and the first implementation did, let an
    N-interface router accept N times the real load.
37. **The built-in CAR profiles use their intended values** (14.7, deliberate): the real model
    registers "All Traffic Limit" and "HTTP Traffic Limit" with an uninitialised class of service
    because the registration writes into a by-value copy, so their configured rate, bursts and
    actions never take effect. We register the evident intent (2 Mbit/s and 1 Mbit/s with bursts
    1,000,000 / 2,000,000 bits), including an exceed action of Drop on `All Traffic Limit`, which
    the real code does not set either -- a rate limiter without one would never police anything.
38. **RED's idle decay is raised over whole 1 ms steps** (14.6, our build): `(1-w)^m` is computed
    by repeated multiplication from the integer number of 1 ms intervals rather than with
    `std::pow` and a fractional exponent, because the result decides whether a packet is dropped
    and `pow` is neither correctly rounded nor portable between libm builds. Taking whole
    intervals also matches the model's own "idle time / assumed small-packet transmission time"
    wording.
39. **A TTL out of range is refused at the entry point** (9.6, our build): OPNET copies the
    `ip_encap_req_v4` TTL into the header unchecked, which is harmless there only because no
    standard transport sets a negative one. We accept 0..255 and the -1 "unset" sentinel and warn
    otherwise, so the sentinel cannot be forged from above, and we test the expiry before the
    decrement so a TTL of 0 cannot be refilled at the next hop.

---------------------------------------------------------------------------------------------------

## 21. Acceptance tests (our C++ implementation must pass)

Each test is analytic (deterministic expected value) unless marked statistical. "Default node" =
router with `gateway` enabled, Central Processing, forwarding rate R pps, Memory Size M bytes, no
QoS; host = `gateway` disabled.

**Encapsulation / headers**
1. A 1000-byte UDP PDU sent by a host produces an `ip_dgram_v4` of exactly 160 + 8000 bits with
   `orig_len = frag_len = 1000`, `ttl = 32`, `tos` = ICI value, `protocol = 17`, `ECT` = ICI ECN,
   `CE = 0`, `ident` = n for the n-th locally originated datagram (starting at 0).
2. ICI version 4 and version 6 both accepted; a PDU whose stream has no registered protocol aborts;
   a missing ICI aborts (reproduce as error results, not crashes).
3. IS-IS PDU: `orig_len = bytes - 20` and an installed request ICI with `out_intf_index`.
4. Decapsulation delivers an indication ICI with src/dest/interface address/major+minor port/ToS/CE;
   IGRP/EIGRP additionally get mtu/load/speed/reliability; OSPF/IGRP/EIGRP arriving at a host are
   dropped; unknown protocol dropped with no `IP.Traffic Dropped` sample.

**Forwarding and TTL**
5. Linear chain H1 - R1 - R2 - H2 (static or direct routes): a packet reaches H2 with TTL 30;
   `IP.Number of Hops` at H2 = 3; H1's `-->` statistic also 3. (33 - 30 = 3.)
6. A packet entering a router with TTL 1 is dropped there (reason "Routing Loop"), one
   `IP.Traffic Dropped` sample locally and globally, no ICMP generated, no decrement for locally
   delivered packets (a packet to the router's own address with TTL 1 is accepted).
7. Router with routes 10.0.0.0/8 via A and 10.1.0.0/16 via B: 10.1.2.3 -> B, 10.2.0.1 -> A, 11.0.0.1 ->
   dropped "No route to destination" unless a gateway of last resort exists; with a 0/0 route it is
   used; between two 0/0 routes the lower admin distance wins.
8. A packet addressed to a router's own interface address is delivered up even when a more specific
   route for a covering prefix was installed by another protocol (local /32 route).
9. Host H with interfaces on 192.168.1.0/24: packet to 192.168.1.9 goes on-link with next hop =
   destination; to 10.0.0.1 with default route 192.168.1.1 -> next hop 192.168.1.1; without a default
   route -> drop "No Route to Destination". Lower-layer packet to 192.168.1.9 arriving at H (not its
   address) -> drop "Dropped on a non-routing node".
10. Host sends to 255.255.255.255: one copy per active, connected, non-loopback interface, each with
    source = that interface's address, TTL 1, next hop = that interface's subnet broadcast; routers
    receiving it deliver up and do not forward. A subnet-directed broadcast 192.168.2.255 from a host
    on 192.168.1.0/24 through router R: R delivers nothing up (not its subnet), forwards on the
    192.168.2.0 interface with TTL 1 (2 before the decrement); a host on 192.168.2.0 receives it with
    TTL 1 and delivers it up.
11. Source address of a locally originated packet with unspecified source = address of the output
    interface; a packet a host sends to itself is delivered up with source = destination.
12. Shutdown interface: packets received on it are dropped "Shutdown Interface"; packets routed to it
    are dropped "Rejected at Shutdown Interface"; shutdown interfaces contribute no connected routes.
    Unconnected output interface -> "Output Interface is Unconnected".

**Fragmentation / reassembly**
13. 3000-byte payload, output MTU 1500, PPP link: 3 fragments with payloads 1480, 1480, 40 bytes,
    total sizes 1500, 1500, 60 bytes (+56 bits each on the wire), offsets 0, 1480, 2960, same ident,
    `frag=1`; `IP.Traffic Sent` gets 3 samples; `IP.Processing Delay` written once (before
    fragmentation).
14. Same with `DF=1`: one drop "Packet with DF Bit Set Required Fragmentation", nothing sent.
15. Fragments of two different datagrams interleaved and arriving out of order are reassembled
    correctly at the destination; an incomplete datagram never produces a delivery; the delivered
    datagram has `frag_len = orig_len`, `offset 0`, `frag 0` and carries the last fragment's
    receiving-interface information.
15b. Reassembly timeout: two of three fragments of datagram D arrive at t = 0 and t = 1 s; the third
    arrives at t = 125 s. Nothing is delivered at 125 s (the partial payload was flushed at t = 120 s,
    measured from the first insertion) and the late fragment starts a new, incomplete reassembly;
    no `IP.Traffic Dropped` sample and no log entry are produced by the flush. If instead the third
    fragment arrives at t = 119 s the datagram is delivered. A datagram whose fragments all arrive
    within 120 s but spaced 50 s apart is also delivered (the timer is not reset per fragment).
16. Transit routers never reassemble (fragments are forwarded individually; a 1500-byte fragment
    crossing a 576-byte MTU link is re-fragmented: ceil(1480/556) = 3 fragments).

**Processing delay**
17. Default node, R = 50,000 pps: a packet arriving at an idle CPU leaves IP exactly 20 us later;
    with "bits/second" units and 1e9 bps a 1500-byte packet takes 12 us; in Efficiency Mode 0 delay.
    Two back-to-back arrivals: the second waits for the first (FIFO), `IP.Processing Delay` samples
    20 us and 40 us. Deterministic arrivals exceeding `M` bytes in the buffer are dropped with
    "Buffer overflow".
18. Slot based: packets between interfaces on different slots are served twice (input slot service,
    then output slot service); same-slot packets once; `ip_encap`-originated packets go through the
    central CPU then the output slot.
19. IP cloud with constant latency L and discard ratio 0: a packet leaves `L` after arrival; two
    packets arriving at the same time on the same output port of speed S leave at `L` and `L +
    bits_1/S`; `IP.Packet Latency` records L and L + bits_1/S. Discard ratio 100 drops everything.

**Route table**
20. Insert prefix P from OSPF (distance 110) then from RIP (120): FIB uses OSPF, RIP is backup;
    delete OSPF -> RIP route becomes active (re-installed with metric 1 for static; protocol's own
    for dynamic). Two OSPF next hops for P with equal metric: per-packet load balancing selects each
    with probability 0.5 (statistical, seeded); metrics 10 and 20: probabilities 2/3 and 1/3;
    `Multipath Routes Threshold` 1 -> always the first hop. Destination-based: a given (src,dst) pair
    always uses the same hop until the table changes.
21. Static route whose next hop is reachable only through a default route stays unresolved (not in
    FIB) until a specific route to the next hop appears; Null0 static route drops matching packets
    with "Null0 next hop". Default-route preference rules of 13.5 reproduced with three candidates.
22. Link failure on interface X removes X's connected and local routes immediately and sets
    `link_status 0`; recovery re-inserts them; `Route Table.Size` reflects both (local routes not
    counted).
23. Route table statistics: adding 3 routes writes 3 `Number of Route Additions` samples and
    `Size` 1,2,3.

**QoS**
24. FIFO on a 1 Mbps interface with reserved fraction 1.0: packets of 1000 bytes arriving at t=0,0,0
    leave at 0, 8 ms, 16 ms; queuing delays 0, 8, 16 ms; `Hold Queue Capacity` smaller than 3000 bytes
    drops the third ("IP.Traffic Dropped").
25. PQ: with a saturated low-priority queue a high-priority packet is served next after the current
    service completes. CQ with byte counts 1000/2000 and 500-byte packets: service pattern
    2 : 4 packets per cycle (byte counter resets per turn; a queue exceeding its count by one packet
    is allowed since the test is `served < count`).
26. WFQ with weights 1:3 and both queues continuously backlogged with equal-size packets: long-run
    share 25%/75%; finish-time computation reproduces the formula in 14.4 for a given arrival trace.
    MDRR with quantum `MTU + 512 * pct` and DWRR deficit semantics reproduce the per-round byte
    shares.
27. RED: with n = 9, min 20, max 40, denominator 10 the drop probability at `avg = 30` is 0.05;
    `avg` recursion and idle decay follow 14.6; an ECT packet selected for drop with CE-marking on is
    enqueued with `CE = 1`.
28. CAR (deterministic, debts start at 0): one class, `Average Rate` 100,000 bytes/s, `Conform Burst`
    10,000, `Excess Burst` 20,000 (extended = 10,000), conform = transmit, exceed = drop. Ten
    1000-byte packets all at t = 0 (bucket empty, no refill): outcomes in order are
    C C C C X C X C X C — (actual, compounded) after each: (1000,1000) (2000,3000) (3000,6000)
    (4000,10000) [5th: 15000 > 10000 -> exceed, compounded := 0] (5000,5000) [7th: 11000 -> exceed]
    (6000,6000) [9th: 13000 -> exceed] (7000,7000). Then at t = 1 s one 1000-byte packet: refill
    100,000 repays the 7000 debt, bucket capped at 10,000, `1000 < 10000` -> conform, tokens 9000.
    `IP Interface.CAR Incoming Traffic Dropped (packets/sec)` receives 3 impulses; the exceed action
    "set precedence 3 + transmit" instead rewrites the top three ToS bits and forwards.
29. Routing-protocol packets (OSPF/IGRP/EIGRP) bypass per-queue and aggregate packet limits but not
    the byte capacity.

**ICMP**
30. Ping pattern Default (1 s, 64 bytes, count 5, timeout 20 s) from H1 to H2 over one router with
    forwarding delay d and link delays: each request is 160 + 64 + 512 bits; 5 requests at
    t0..t0+4; `IP.Ping Requests Sent` 5 samples; replies carry TTL 32 at the destination, type 0,
    identifier = spec index, sequence 0..4; `IP.Ping Response Time` = exact round trip (2 x (link
    delays + d + transmission times)); `IP.Ping Replies Received` 5. With `Maximum Repetition Count`
    2 and inter-repetition 10 s, the second session starts 10 s after the fifth request.
31. A reply arriving after the timeout is not counted; a reply whose source module id does not match
    is ignored and logged; a request to an unreachable destination produces one timeout log entry
    for the first request only and no ICMP error.
32. Echo request to the router's own address is answered locally (no TTL decrement).

**Statistics semantics**
33. `IP.Traffic Received` counts only lower-layer packets that pass all pre-routing checks; a packet
    dropped by an inbound ACL/CAR is counted in `IP.Traffic Dropped` but not in `Traffic Received`.
34. `IP.End-to-end Delay` per flow equals `now - creation time` of the datagram's payload creation
    (packet creation time of the IP packet) for unicast deliveries only; jitter equals the absolute
    deviation from the running mean of that flow.

**Determinism**
35. All random choices (load balancing, RED, cloud latency/discard, ping start-time distributions,
    compression ratios) draw from the module's seeded RNG stream; identical seeds give identical
    traces with 1/2/4/8 threads.

**Failure/recovery, processing model, ping fallback**
36. Ping demand with pattern "Default" and no "IP Attribute Config" node: in strict-compatibility
    mode the demand is ignored with one log entry and no request is ever sent (OPNET behaviour,
    15.2); in default mode the fallback pattern {1 s, 64 B, 5, 20 s} is used and test 30's results
    are reproduced. A pattern name that exists in neither place is always ignored with a log.
37. Link failure at t = 10 s on router R's interface X: R's handler runs with code -9001 inside the
    failure event (not one event later); the first packet routed through X that is processed after
    the failure event is dropped "No route to destination" (or takes the backup route if one exists).
    Recovery at t = 20 s (code -9002) re-inserts the connected and local routes at exactly 20 s. Node
    failure/recovery deliver -9003/-9004 and recovery flushes queued input packets. A failure of a
    link not attached to R produces no callback on R.
38. Slot-based processing: the central CPU's completion is a scheduled process-interrupt event at
    `now + service time` (indistinguishable in trace from 12.1); the slot CPUs' completions are self
    interrupts with code 0 (incoming) or 1 (outgoing); event ordering with equal timestamps follows
    the kernel's FIFO rule for simultaneous events.
39. Recursive route lookup through a chain of 15 static routes each pointing at the next route's
    prefix resolves; a chain of 16 fails with the "invalid routing table" log and the packet is
    dropped "No route to destination"; a two-route loop fails after detection, not after 15 steps.

---------------------------------------------------------------------------------------------------

## 22. Verification index

- FSM state/transition tables: `ip_dispatch.pr.c` (lines ~12780–13120), `ip_encap_v4.pr.c`,
  `ip_icmp.pr.c`, `ip_output_iface.pr.c`, `ip_rte_central_cpu.pr.c`, `ip_rte_distrib_cpu.pr.c`,
  `ip_rte_slot.pr.c`, `ip_rte_cloud.pr.c` (generated FSM macros).
- Forwarding pipeline: `ip_rte_support.ex.c` functions for packet arrival, packet send, interface
  forward direct, outgoing checks, datagram dest get (host/gateway/direct-connected), broadcast,
  fragment/frag send, received/sent statistics, link header adjust, options process, received
  interface index.
- Route table: `ip_cmn_rte_table.ex.c` (entry add, lookup cache, ptree lookup, next hop pick,
  recursive lookup, default route compare, gateway of last resort, static route add, hop num),
  `ip_rte_table_v4.ex.c` (static table parse/install), `ip_dispatch.pr.c` (directly connected
  insert, default route process, route table init, fail/rec handle).
- QoS: `oms_qm.ex.c` (packet process/enqueue/dequeue, queue select per scheme, finish time, RED,
  extract handler), `ip_qos_support.ex.c` (classifier, enqueue test, service time, CAR, LLQ limit,
  congestion threshold, weights recalculation, info assign, PQ priority mapping),
  `ip_qos_attr_def_support.ex.c` (default profiles), `ip_output_iface.pr.c` (init, enqueue, send,
  statistics registration).
- ICMP: `ip_icmp.pr.c` (all), `ip_icmp_pk.h`, `ip_icmp_echo.pk.m`, `ip_attribute_definer.pr.m`
  (ping pattern defaults decoded from the binary attribute block: Packet Size 64, Count 5,
  Timeout 20), `ip_attr_def_support.ex.c` (fallback pattern).
- Attributes: `ip_dispatch.pr.m` string/binary blocks (interface info columns, MTU symbol map
  decoded as 16-bit values, processing information, load balancing, simulation attributes),
  `ethernet4_slip8_gtwy_adv.nd.m` (node defaults: forwarding rate 50,000 decoded as IEEE double).
- Process `ip_observer`: `ip_observer.pr.c` (two-state FSM; client invocation by forced remote
  interrupt), `ip_observer.h` (codes -9001..-9004, window -9010/-9000), `ip_dispatch.pr.c` (FAIL_REC
  macro; unused -99 constant; `op_sar_buf_options_set` timed flush of the reassembly buffer).
- Ping fallback key mismatch: `ip_attr_def_support.ex.c` (insert under "IP Ping Information"),
  `ip_icmp.pr.c` (lookup under "IP Ping Parameters"), `ip_attribute_definer.pr.m` (parse of
  "IP Ping Parameters").
- CAR: `ip_qos_support.ex.c` (policy limit function, read in full), `ip_dispatch.pr.c` (CAR state
  allocation: only bucket and timestamp initialised), `oms_qm.h` (CAR state record fields).
- Packet/ICI formats: `ip_dgram_v4.pk.m`, `ip_icmp.pk.m`, `ip_icmp_echo.pk.m`, `ip_gre.pk.m`,
  `ip_encap_req_v4.ic.m`, `ip_encap_ind_v4.ic.m`, `inet_encap_req.ic.m`, `inet_encap_ind.ic.m`,
  `ip_rte_req_v4.ic.m`, `ip_rte_ind_v4.ic.m`, `ip_arp_req_v4.ic.m`, `ip_arp_ind_v4.ic.m`,
  `ip_mac_req.ic.m`, `ip_qos_info.ic.m`, `ip_rte_slot.ic.m`, `ip_ext_route.ic.m`,
  `ip_fail_rec_ind.ic.m`, `ip_rte_table_import.ic.m`.
