# Behaviour specification: Ethernet (CSMA/CD, hub, switching/bridging 802.1D/802.1w/802.1Q), ARP

Status: implementation-ready behaviour spec for the NetLab `ethernet` and `arp` modules.
Target: functional 1:1 parity with OPNET Modeler 14.5 standard models. Written from study of the
real installation; no OPNET text or code is reproduced here, only names, numbers, orderings and
behaviour described in our own words (see `sim/CONTRACT.md`, clean-room rule).

Every statement carries a source tag in square brackets:

| Tag | Meaning |
|---|---|
| `[mac.c]` | `std/ethernet/ethernet_mac_v2.pr.c` (generated C of the MAC process) |
| `[hub.m]` | `std/ethernet/ethernet_hub_v2.pr.m` (strings of the binary process model; the transition records were decoded byte-wise: state ids, source/destination, condition and executive strings) |
| `[macif.m]` | `std/ethernet/ethernet_mac_interface.pr.m` |
| `[sink.m]` | `std/ethernet/eth_sink_v2.pr.m` |
| `[eth.pk]` | `std/ethernet/ethernet_v2.pk.m`; `[coax.pk]` = `std/ethcoax/ethernet.pk.m` |
| `[arp.pk]` | `std/ip/arp_v2.pk.m`; `[bpdu.pk]`, `[tcn.pk]`, `[mst.pk]`, `[lacp.pk]` = `std/bridges/{bpdu_format,tcn_bpdu,mst_bpdu,lac_pdu}.pk.m` |
| `[ici:*]` | `.ic.m` files: `eth_mac_ind`, `mac_request` (std/base), `ip_mac_req`, `ip_arp_req_v4`, `ip_arp_ind_v4`, `bridge_indication` |
| `[arp.c]` | `std/ip/ip_arp_v4.pr.c`; `[arp.m]` = `ip_arp_v4.pr.m` (attribute defaults) |
| `[disp.c]` | `std/bridges/bridge_dispatch_v2.pr.c`; `[disp.m]` = `.pr.m` (attribute defaults) |
| `[mre.c]` | `std/bridges/bridge_mac_relay_entity_v2.pr.c` |
| `[bpe.c]` | `std/bridges/bridge_protocol_entity.pr.c` |
| `[bsup.c]` | `std/bridges/bridge_support.ex.c`; `[bhdr.h]` = `std/include/bridge_header.h`; `[bsup.h]` = `bridge_support.h` |
| `[esup]` | `std/ethernet/ethernet_support.ex.c` + `std/include/ethernet_support.h` |
| `[aa.h]` | `std/include/oms_auto_addr_support.h`; `[arp.h]` = `std/include/ip_arp.h`; `[simattr.c]` = `std/ip/ip_sim_attr_cache.ex.c` |
| `[aa.c]` | `std/utilities/oms/oms_auto_addr_support.ex.c` (auto-address allocation algorithm) |
| `[nd:*]` | node models `ethernet_wkstn_adv`, `ethernet4_switch_adv`, `ethernet16_hub_adv`, `ethernet4_bridge_adv` (`.nd.m` strings) |
| `[lk:*]` | link models `10BaseT_adv`, `100BaseT_adv`, `1000BaseX_adv`, `10Gbps_Ethernet_adv` (`.lk.m`, second model tree `~/ns_work/models/x/models/std/ethernet`) |
| `[ps:*]` | pipeline stages `dpt_txdel`, `dpt_txdel_bgutil`, `dpt_propdel`, `dpt_propdel_bgutil`, `dpt_error`, `dpt_ecc`, `ecc_zero_err`, `error_zero_err`, `dbu_*`, `link_delay.ex.c` (same tree, `links/`) |
| `[coaxmac.m]`, `[defer.m]` | `std/ethcoax/eth_mac_v2.pr.m`, `eth_defer_v2.pr.m` |
| `[lacp.c]`, `[mst.c]`, `[pvst.c]` | `std/bridges/{lacp_l2,mst_bpe,pvst_bpe}.pr.c` (skeleton only) |
| `[notes]` | `docs/opnet-study/0x-*.md` |
| `[RFC/IEEE]` | the standard says so; `[inferred]` | not directly observed, deduced |

Table of contents

1. Module and process inventory, node models, module graphs
2. Addressing model and auto-address assignment
3. Packet formats
4. ICIs (interface control information) and their fields
5. `ethernet_mac_v2` (the MAC)
6. `ethernet_hub_v2` (repeater hub)
7. `ethernet_mac_interface` and `eth_sink_v2` (generic station)
8. Bus Ethernet (`ethcoax`): `eth_mac_v2`, `eth_defer_v2`
9. Links and transceiver pipeline
10. Bridge / switch: `bridge_dispatch_v2`
11. Bridge / switch: `bridge_mac_relay_entity_v2` (relay, filtering database, VLAN, QoS)
12. Bridge / switch: `bridge_protocol_entity` (STP 802.1D and RSTP 802.1w), MSTP/PVST/LACP outline
13. ARP: `ip_arp_v4`
14. Simulation-wide attributes (efficiency switches)
15. Known simplifications and deviations from the standards
16. Acceptance tests our implementation must pass
17. Open items / not verified

---

## 1. Module and process inventory

### 1.1 Processes

| Process model | Module type | Role | Source |
|---|---|---|---|
| `ethernet_mac_v2` | queue (one subqueue, index 0) named `mac` or `mac_<n>` | IEEE 802.3 MAC: encapsulation, CSMA/CD half duplex, full duplex, frame bursting (1 Gbps HDX), reception filter, VLAN tag handling, statistics | `[mac.c]` `[nd:*]` |
| `ethernet_hub_v2` | processor named `hub` | Repeater hub: deference/collision arbitration for all attached MACs, forwarding of frames to all other ports | `[hub.m]` `[nd:hub]` |
| `ethernet_mac_interface` | processor | Generic "LLC" between a traffic source/sink and the MAC: chooses destination MAC addresses, builds the `mac_request` ICI | `[macif.m]` |
| `eth_sink_v2` | processor | Discards everything it receives (example higher layer) | `[sink.m]` |
| `eth_mac_v2` (ethcoax) + `eth_defer_v2` | queue + processor | Older bus (coax, 10 Mbps) CSMA/CD MAC with a separate deference process driven by statistic wires | `[coaxmac.m]` `[defer.m]` |
| `bridge_dispatch_v2` | queue (>= 2 subqueues: 0 = BPDU, 1 = data) named `eth_switch` (switch) or `stb_bridge_functions` (bridge) | Root process of a bridge/switch: configuration parsing, port map, bridge ID, accepting frames from the port MACs and dispatching to child processes | `[disp.c]` `[nd:switch]` `[nd:bridge]` |
| `bridge_mac_relay_entity_v2` | child of dispatch | Relay: per-frame service time, filtering database (learning/aging), forwarding/flooding, VLAN ingress/egress, optional output-port QoS queues | `[mre.c]` |
| `bridge_protocol_entity` | child of dispatch | Spanning tree (802.1D) and rapid spanning tree (802.1w) bridge protocol entity, timers, BPDU generation/processing | `[bpe.c]` |
| `mst_bpe`, `pvst_bpe`, `lacp_l2` | children of dispatch | MSTP (802.1s), per-VLAN STP (Cisco PVST), link aggregation (802.3ad). Same 4-state skeleton as `bridge_protocol_entity` (`init, idle, busy, Timer_pr`); LACP states `INIT, WAIT, TX_LACPDU, RX_LACPDU, PORT_SELECTION, PORT_FAILREC`. Out of scope for wave 3 beyond what section 12.6 lists | `[mst.c]` `[pvst.c]` `[lacp.c]` |
| `ip_arp_v4` | processor named `arp` | ARP cache per interface, request/reply, queueing of IP datagrams awaiting resolution, VLAN sub-interface mapping, "simulation efficiency" shortcut | `[arp.c]` |

### 1.2 Node models and module graphs

End station (`ethernet_wkstn_adv`, same skeleton for `ethernet_server_adv`) `[nd:wkstn]`:

```
application -> tpal -> tcp/udp -> ip_encap -> ip (ip_dispatch) -> arp (ip_arp_v4) -> mac (ethernet_mac_v2)
                                                                         ^                |  ^
                                                                         |                v  |
                                                        hub_rx_0_0 (pt_rx) ----stream---> mac ---stream---> hub_tx_0_0 (pt_tx)
```

- Modules: `ip_encap`(ip_encap_v4), `arp`(ip_arp_v4), `tcp`(tcp_manager_v3), `tpal`(tpal_v3), `application`(gna_clsvr_mgr), `rsvp`, `ip`(ip_dispatch), `rip`(rip_v3), `udp`(rip_udp_v3), `CPU`(server_mgr), `dhcp`(dhcp_mgr), `mac`(ethernet_mac_v2), `hub_rx_0_0`(nd_ptp_receiver, packet format `ethernet_v2`), `hub_tx_0_0`(nd_ptp_transmitter) `[nd:wkstn]`.
- The MAC finds its neighbours at run time, not by fixed stream numbers (section 5.4). The MAC-to-transceiver streams are the ones whose remote stream index is 0 (channel 0) `[mac.c]`.
- Two statistic wires into the MAC: `point-to-point transmitter.busy` -> instat 0 (`TRANSMITTING_INSTAT`), `point-to-point receiver.busy` -> instat 1 (`RECEIVING_INSTAT`) `[mac.c]` `[nd:switch]` (the switch node shows the same wiring per port: `hub_tx_<n>_to_mac_<n>_stat` instat 0, `hub_rx_<n>_to_mac_<n>_stat` instat 1).
- Promoted node attributes relevant here: `Ethernet Parameters` = `mac.MAC Parameters`; `ARP Parameters` = `arp.ARP Parameters` `[nd:wkstn]`.

Switch (`ethernet<N>_switch_adv`, N in {4,8,16,32,64,128}) and bridge (`ethernet<N>_bridge_adv`, N in {2,4,8,16}) `[nd:switch]` `[nd:bridge]`:

```
hub_rx_<n> --> mac_<n> --> eth_switch (bridge_dispatch_v2, queue)
hub_tx_<n> <-- mac_<n> <--
```

- Stream convention: `mac_<n>_to_eth_switch` has src stream 1 on the MAC and dest stream `n` on the switch; `eth_switch_to_mac_<n>` has src stream `n` on the switch and dest stream 1 on the MAC. **Stream 2** of each MAC is towards its transceivers, not stream 0 `[nd:switch]`. (Corrected 2026-12-18: this line said stream 0 until the node model was read mechanically. `ethernet4_switch_adv` wires `hub_rx_to_mac_00` as src stream 0 / dest stream 2 and `mac_0_to_hub_tx0` as src stream 2 / dest stream 0; `ethernet4_bridge_adv` is identical. Nothing behavioural rested on it -- the MAC finds a transceiver stream by asking whether the far module is one, never by index, section 5.4 -- which is why the error survived every suite. See sim/docs/node-models.md.)
- Promoted attributes: `Bridge Parameters` = `<queue>.Bridge Configuration`, `Switch Port Configuration` = `<queue>.Port Configuration`, `Switch Port Group Configuration`, `VLAN Parameters` = `<queue>.VLAN Configuration`, `LACP System Priority`, `Ethernet Parameters (P<n>)` = `mac_<n>.MAC Parameters` `[nd:switch]`.
- The only difference between the "bridge" and "switch" node models is the name of the queue module and the default MAC-parameter preset (`Default (Switch)`); both run the same three processes `[nd:switch]` `[nd:bridge]`.
- Statistic groups: `Bridge.*`, `RSM.*`, `Switch Output Port.*` (QoS queues, one set per queue) and `VLAN.*` (per-VLAN, dimensioned `VLAN <id>`); see section 11.6 `[mre.c]` `[disp.c]` `[bpe.c]`.

- Station stream convention `[nd:station]`: the MAC keeps **stream 0** for its higher layer (`eth_mac_intf` src stream 1 to MAC dest stream 0, MAC src stream 0 back to `eth_mac_intf` dest stream 1) and reaches its transceivers on **streams 2..5** -- `hub_rx0` channels 0..3 into MAC streams 2..5, MAC streams 2..5 out to `hub_tx0` channels 0..3. The shipped station's transmitter and receiver each declare four channels; why, and whether traffic can reach channels 1 to 3, is open (sim/docs/node-models.md section 3). Read mechanically 2026-12-18.
- The coax MAC (`eth_mac_v2`) is the exception: its streams are FIXED and read by number, 0 for the bus transceivers and 1 for the higher layer (section 16).

Hub (`ethernet<N>_hub_adv`, N in {4,8,16,32,64,128,256}) `[nd:hub]`:

```
hub_rx<n> (pt_rx) --stream (dest stream n)--> hub (ethernet_hub_v2) --stream (src stream n)--> hub_tx<n> (pt_tx)
hub_rx<n>  --statwire "point-to-point receiver.busy" --> hub instat n
```

- No queue, zero processing time, all ports must run at the same rate, hub-to-hub links are forbidden `[nd:hub]` `[hub.m]`.

### 1.3 Process registry (how modules discover each other)

OPNET uses a model-wide process registry; each process publishes attributes and others query them. Our implementation needs an equivalent registry with these records `[mac.c]` `[hub.m]` `[macif.m]` `[arp.c]` `[disp.c]`:

| Publisher | Attribute (key = value) |
|---|---|
| `ethernet_mac_v2` | `protocol = "mac"`, `mac_type = "eth_hub"`, `module objid`, later `auto address handle`, `hl_stream` (stream index from higher layer), `mac_if_objid`, `operation_mode` (0 half, 1 full), `link_speed` (bit rate), `address` (final 48-bit-stored address) |
| `ethernet_hub_v2` | `protocol = "eth_hub"` |
| `ethernet_mac_interface` | `location = "mac_if"`, `subnet` |
| `ip_arp_v4` | `protocol = "arp"`, `location = "mac_if"` |
| `bridge_dispatch_v2` | `protocol = "bridge"` (+ the filtering database pointer, port count, port map for LANE) |
| IP (`ip_dispatch`) | `protocol = "ip"`, `module data`, `module objid` |
| IPX broadcast interface | `protocol = "ipx_bcast_intf"` |
| gateway marker | `gateway node = "gateway"` (a node-level record found by the MAC) |
| SITL gateway | `SITL Interaction` numeric attribute |

Lookups done by the MAC: a neighbour with `location="mac_if"` (its higher layer; zero neighbours is allowed, >1 is a fatal error); a neighbour with `protocol="ipx_bcast_intf"` (optional second higher layer); any process in the same node with `protocol="bridge"` (then the MAC is a bridge port); any node-level `gateway node` record (then `mac_port_of_a_gateway_node`) `[mac.c]`.

---

## 2. Addressing model

- A MAC address is configured as a 32-bit integer attribute `Address` (or `Auto Assigned`), and stored internally as a 64-bit integer whose upper 16 bits are zero; the model documents it as a 48-bit address `00:00:xx:xx:xx:xx` `[mac.c]`.
- Special values used on the wire and in ICIs (all negative, so they never collide with assigned addresses) `[mac.c]` `[bhdr.h]` `[hub.m]`:

| Value | Name | Meaning |
|---|---|---|
| -1 | `ETH_MAC_BROADCAST_ADDR` / `MAC_BROADCAST_ADDR` / `BROADCAST_ADDR` | broadcast destination (and "any destination" in the MAC interface) |
| -2 | `BRIDGE_BROADCAST_ADDR` | destination of STP/RSTP BPDUs ("all bridges"); hubs treat it like broadcast |
| -3 | `STBC_MULTICAST_ADDR` | slow-protocols (LACP) multicast |
| -4 | `PVST_BPE_MCAST_ADDR` | Cisco PVST BPDU multicast |
| -99 | `ETH_MAC_UNSPECIFIED_ADDR` | "no address" (initial value of the aggregation group address) |
| -2 (interface only) | `MAX_DEST_ADDR` / `MIN_DEST_ADDR` | sentinel "Maximum/Minimum Dest Address" in `ethernet_mac_interface` |

- IP-multicast MAC detection: an address is a multicast address if `(addr >> 23) == 131260` (i.e. `01:00:5E:00..7F:xx:xx`) or `(addr >> 32) == 0x3333` (IPv6 multicast) `[mac.c]`.
- Auto-assignment (`oms_aa`): all MACs of all technologies rendezvous on the category string `"MAC Addresses"`, attribute `"Address"`. The package resolves `Auto Assigned` (-2) to a free integer, detects duplicate static assignments, and keeps a destination-status flag per address (`Valid`/`Invalid Destination`). MACs in bridge/switch nodes set their own address to `Invalid Destination` so random traffic generators never pick them `[aa.h]` `[mac.c]`. Constants: `OMSC_AA_AUTO_ASSIGN=-2`, `OMSC_AA_UNINIT_ADDR=-3`, `OMSC_AA_BROADCAST=-1`, `OMSC_AA_NO_ATTR=-4` `[aa.h]`.
- Allocation algorithm `[aa.c]`: phase 1 (every MAC's `INIT` enter) only counts registrations, giving the pool size `elem_count`. Phase 2 runs in each MAC's `INIT` exit, in event order, against an array of `elem_count` slots whose index is the address:
  - `Auto Assigned`: take the lowest free slot at or above a running cursor (`next_dyn_addr`), write the value back into the `Address` attribute and advance the cursor. With no static addresses the N MACs therefore get 0, 1, ..., N-1 in registration order.
  - static address `< elem_count`: claim that slot; if a dynamically assigned MAC already sits there it is bumped to the next free slot (its attribute is rewritten). A second static claim on the same value ends the simulation ("Multiply assigned explicit MAC address").
  - static address `>= elem_count`: kept in a side list sorted ascending (duplicates fatal).
  - when the last MAC has registered (`assign_count + unconnected_count == elem_count`) and the side list is not empty, the array is compacted: records above the first free slot are shifted down and the large statics are appended, so that index-based destination picking (section 7.1) is uniform over all valid records. Unconnected MACs register but take no address.
  - Consequence for 1:1 results: the integer that appears as a station's MAC address depends on the order of the time-0 `INIT`-exit events of all MACs (plus the bump rule); our runner must create and initialise MAC modules in the same order as OPNET's module traversal (node order in the network file, then module order inside the node) `[aa.c]` `[inferred: traversal order]`.
- Bridge identifier: 64 bits = `priority (16) << 48 | bridge address (48)`, held in an **unsigned** 64-bit field (`OpT_uInt64` in `[bhdr.h]`, for `bridge_id`, `designated_root` and `designated_bridge` alike), so the default priority 32768 sets bit 63 without making the identifier negative and all comparisons (root election, `supersedes`, designated-port selection) are unsigned. Implementing them signed inverts every election between a configured priority below 32768 and the default one. Port identifier: 16 bits = `priority (8) << 8 | port number (8)`; MSTP uses only 4 priority bits in each (`STBC_MSTP_BRIDGE_PRIO_BITSIZE 4`, `STBC_MSTP_PORT_PRIO_BITSIZE 4`, 12-bit port number) `[bhdr.h]` `[bpe.c]`. Choice of bridge address: section 10.4. **[corrected 2026-12-09: the field is unsigned; the first draft said only "64 bits".]**

---

## 3. Packet formats

Sizes are in bits. "set/unset" is the OPNET field state: an unset field contributes 0 bits to the packet size.

### 3.1 `ethernet_v2` `[eth.pk]` `[esup]`

| Field | Type | Bits | Default | Notes |
|---|---|---|---|---|
| `preamble` | information | 64 | 0, set | counts 64 bits (preamble + SFD) |
| `data` | packet | inherited | unset | encapsulated higher-layer packet |
| `fields` | structure | 144 | unset until set by MAC | struct {dst_addr (int64), src_addr (int64), type (int), fcs (int), last_sent_mac_id (int), submit_time (double)}; the 144 bits model dst 48 + src 48 + type 16 + fcs 32 |
| `tag` | structure | 32 | unset | 802.1Q tag {TPID 16 (size only), priority 3, CFI 1 (size only), VID 12}; `VID = 0` means "no VLAN, priority only" |

- Header overhead without tag = 64 + 144 = 208 bits (26 bytes); with tag 240 bits. The switch QoS code uses exactly `mac_header_size = 208`, `tag_size = 32`, `ifs_size = 96` for Ethernet `[mre.c]`.
- `last_sent_mac_id` and `submit_time` are modelling fields (0 bits): the object id of the sending MAC (used to drop one's own frame echoed by a hub) and the time the frame was created (end-to-end delay statistic) `[mac.c]` `[esup]`.
- `type` values seen: `0x0800` IP (`NET_PROT_IP`), `0x0806` ARP (`NET_PROT_ARP`), `0x86DD` IPv6, `0x900`-class IPX (`OMSC_PROTOCOL_TYPE_IPX`), `1` = STP (`StbC_Spanning_Tree_Protocol`), `2` = LACP (`StbC_Link_Aggregation_Protocol`) `[arp.h]` `[bhdr.h]` `[mac.c]`. The last two are OPNET-internal, not Ethertypes.
- Minimum frame: if total size (including preamble) < 512 + 64 = 576 bits, the MAC pads the frame to 576 bits (`MIN_FRAME_SIZE 512`, `PREAMBLE_SIZE 64`) `[mac.c]`. Maximum encapsulated payload accepted: 12000 bits (`MAX_DATA_SIZE`), larger higher-layer packets are destroyed with a one-time log `[mac.c]`. `MIN_DATA_SIZE 368` is defined but unused in the code paths read `[mac.c]`.

### 3.2 `ethernet` (ethcoax bus) `[coax.pk]`

| Field | Bits | Default |
|---|---|---|
| `preamble` | 64 | 0 |
| `dst_addr` | 48 | -1 |
| `src_addr` | 48 | -1 |
| `type` | 16 | 0 |
| `data` | inherited | unset |
| `fcs` | 32 | 0 |
| `last_sent_MAC_ID` | 0 | unset |

Header = 208 bits as well.

### 3.3 `arp_v2` `[arp.pk]` `[arp.c]`

| Field | Bits | Default | Set by the model to |
|---|---|---|---|
| `hardware type` | 16 | (set) | 1 (Ethernet) |
| `protocol type` | 16 | (set) | 0x0800 |
| `hardware length` | 8 | 6 | |
| `protocol length` | 8 | 4 | |
| `arp opcode` | 16 | unset | 1 request, 2 reply (`ARPC_REQUEST`, `ARPC_REPLY`) |
| `src hw addr` | 48 | unset | sender MAC |
| `src protocol addr` | 32 | unset | sender IPv4 |
| `dest hw addr` | 48 | unset | -1 in requests; requester MAC in replies |
| `dest protocol addr` | 32 | unset | target IPv4 |

Total 224 bits (28 bytes) once all fields are set, as RFC 826. Encapsulated in `ethernet_v2`, Ethertype 0x0806; padded by the MAC to 576 bits.

### 3.4 `bpdu_format` (configuration and RST BPDUs) `[bpdu.pk]` `[bpe.c]`

| Field | Type | Bits | Notes |
|---|---|---|---|
| `protocol_id` | integer | 16 | set (0) |
| `protocol_version_id` | integer | 8 | default 0; model writes 0 (STP) or 2 (RSTP) |
| `type` | integer | 8 | 0x00 config, 0x02 RST, 0x80 TCN |
| `flags` | integer | 8 | bit0 TC, bit1 Proposal, bits2-3 role (00 master/unknown, 01 alternate/backup, 10 root, 11 designated), bit4 Learning, bit5 Forwarding, bit6 Agreement, bit7 TCA (STP) |
| `root_id` | int64 | 64 | |
| `root_path_cost` | floating point | 32 | OPNET stores cost as a double in the model |
| `bridge_id` | int64 | 64 | |
| `port_id` | integer | 16 | |
| `message_age`, `max_age`, `hello_time`, `forward_delay` | floating point | 16 each | seconds (doubles in the model) |
| `version1_length` | information | 8 | unset for STP; set (adds 8 bits) for RST BPDUs |

Size: 280 bits for a configuration BPDU (`BPDU_SIZE 280` constant agrees), 288 for an RST BPDU. Carried inside `ethernet_v2` (type 1, dst -2) -> 488/496 bits before padding, so a BPDU frame is always padded to 576 bits.

### 3.5 `tcn_bpdu` `[tcn.pk]`: `protocol_id` 16 (info, set), `protocol_version_id` 8 (default 0), `type` 8 (0x80). 32 bits.

### 3.6 `mst_bpdu` `[mst.pk]`: protocol_id 16, version 8, type 8, flags 8, root_id 64, ext_root_path_cost 32 (integer), regional_root_id 64, port_id 16, message_age/max_age/hello_time/forward_delay 16 each, version1_length 8 (set), version3_length 16, MCID 408 (structure), int_root_path_cost 32, bridge_id 64, remaining_hops 8, MSTI_configuration_messages structure 128 (+ (n-1)*128 bulk when n messages). When received by a plain STP/RSTP entity the field names `ext_root_path_cost`/`regional_root_id` are read in place of `root_path_cost`/`bridge_id` `[bpe.c]`.

### 3.7 `lac_pdu` `[lacp.pk]`: 14 fields `subtype` (models Length/Type+Subtype, value 0x880901), actor_{system_priority 16, system_address 48, key 16, port_priority 16, port 16, state 8}, partner_{same}, `remaining_unused_fields` 760 bits padding to the standard LACPDU size. Not needed for wave 3.

---

## 4. ICIs

All fields are integers unless stated; defaults are the values when nobody sets the field `[ici:*]`.

| ICI | Direction | Fields (type, default) | Notes |
|---|---|---|---|
| `mac_request` (std/base) | higher layer -> MAC (station, bridge) | `dest_addr` (int,0), `protocol_type` (int,-1), `src_addr` (int,0), `pri` (int,0), `svc_class` (int,0), `tk_class` (int,0), `vlan_tag` (structure,0/NIL), `src_mac_addr` (int,-1), `hsrp_info` (structure,NIL), `total_packet_size` (double,0.0), `arrival_time` (double,-1.0) | `ethernet_mac_interface` installs one for the whole run and only sets `dest_addr`. Bridges set `dest_addr`, `src_addr`, `protocol_type`, optionally `vlan_tag`, `src_mac_addr`, `hsrp_info`, `total_packet_size` |
| `ip_mac_req` (std/ip) | ARP -> MAC | `dest_addr` (-1), `protocol_type` (0), `vlan_id` (0), `src_mac_addr` (-1), `hsrp_info` (NIL) | created once by ARP; `vlan_id` = VID of the sub-interface or `OMSC_VLAN_NULL_VID` (0) |
| `eth_mac_ind` | MAC -> higher layer | `dest_addr` (-1), `src_addr` (-1), `protocol_type` (0), `vlan_id` (0) | one ICI created at init and re-used for every delivered frame; `vlan_id` set only when the MAC is not a bridge port |
| `ip_arp_req_v4` | IP -> ARP | `next_addr` (structure: InetT_Address of next hop), `minor_port` (0), `src_mac_addr` (-1), `destroy_after_arping` (0) | `minor_port` = sub-interface index when the interface has VLAN sub-interfaces |
| `ip_arp_ind_v4` | ARP -> IP | `minor_port` (-1), `tunnel_index` (-50) | sent only when a sub-interface index is known |
| `bridge_indication` | dispatch -> relay/BPE (attached to the packet) | `serviced_pkt_info` (structure) | struct {src_addr, dest_addr, protocol_type, port_no, in_strm, time_stamps, hsrp_vmac_addr, hsrp_info_ptr, pvid, user_priority} |

MAC reads from the incoming ICI (any of `mac_request`/`ip_mac_req`): `protocol_type` (if present), `vlan_id` (if present and != 0 a tag with that VID is created) else `vlan_tag` (pointer, may be NIL), `dest_addr` (mandatory, int64), `src_mac_addr` (int64, -1 = none; if set it becomes the frame's source and `hsrp_info` is cached), `src_addr` (int64, used only when promiscuous AND bridge port) `[mac.c]`.

---

## 5. `ethernet_mac_v2`

### 5.1 Constants `[mac.c]`

| Name | Value | Meaning |
|---|---|---|
| `ATTEMPT_LIMIT` | 16 | max transmission attempts per frame |
| `BACKOFF_LIMIT` | 10 | attempts after which the backoff window stops doubling |
| `INTERFRAME_GAP` | 96 / bit_rate s | 96 bit times |
| `BURST_LENGTH` | 65536 / bit_rate s | frame-burst timer (1 Gbps HDX) |
| `MIN_FRAME_SIZE` | 512 | bits, without preamble |
| `PREAMBLE_SIZE` | 64 | bits |
| `GIGABIT_MIN_FRAME_SIZE` | 4096 | bits, carrier extension target |
| `MAX_DATA_SIZE` | 12000 | bits, max encapsulated payload |
| `JAM_SIZE` | 32 | bits transmitted after collision detection |
| `PRECISION_RECOVERY` | 1e-12 s | tolerance in time comparisons |
| slot time | 512 / bit_rate (10M, 100M, 10G) or 4096 / bit_rate (1 Gbps) | backoff unit and late-collision threshold |
| tx completion status codes | 0 late collision, 1 excessive collisions, 2 ok, 3 retransmit pending | |
| interrupt codes | `EthC_Deference_Off`=0, `EthC_Collision_On`=1 (remote, from hub), `EthC_Jam_Over`=2, `EthC_Backoff_Over`=3, `EthC_Intframe_Gap_Off`=4, `EthC_Tx_End`=5 (self), `EthC_Txn_Status_Notify`=6 | |
| statwire indices | in 0 = transmitter busy, in 1 = receiver busy; out 0 = "frame waiting" (unused in this model) | |

Supported bit rates (exact doubles): 1e7, 1e8, 1e9, 1e10. Any other rate on the link logs an error and forces the transmitter channel to 100 Mbps `[mac.c]`.

### 5.2 Attributes (`MAC Parameters` compound, one row) `[mac.c]` `[nd:wkstn]` (defaults from the process model's attribute table, `ethernet_mac_v2.pr.m`)

| Attribute | Type | Default | Meaning |
|---|---|---|---|
| `Address` | integer / `Auto Assigned` (-2) | `Auto Assigned` | 32-bit station address; resolved by auto-assignment at init |
| `Operational Mode` | toggle `Half Duplex`(0) / `Full Duplex`(1) | `Full Duplex` | may be overridden at init (section 5.5) |
| `Promiscuous Mode` | toggle | `Disabled` for host preset `Default (Host)`; `Enabled` in `Default (Switch)` preset | accept all frames |
| `Frame Bursting` | toggle | `Enabled` | only meaningful at 1 Gbps half duplex |
| `pkt_capture_mode` (module attribute) | packet analyzer spec | none | optional capture of received payloads; not part of simulation results |

Presets: `Default (Host)` = {Address Auto, Full Duplex, Promiscuous Disabled, Frame Bursting Enabled}; `Default (Switch)` = same with Promiscuous Enabled `[mac.c (pr.m attribute table): the `Default (Switch)` preset row lists only `Promiscuous Mode = Enabled`, everything else is inherited from `Default (Host)`]`.

Transmitter channel attribute read: `data rate` (channel 0 of the point-to-point transmitter). Receiver: none. Link: propagation delay via the pipeline helper (section 9) `[mac.c]`.

### 5.3 Statistics `[mac.c]`

Local (per MAC) unless stated. "Written when" describes the exact write sequence, which matters for OPNET's bucket/sum-time capture modes.

| Statistic name | Unit | Written when |
|---|---|---|
| `Ethernet.Load (packets)` | packets | each higher-layer packet accepted for transmission: write 1.0 then 0.0 |
| `Ethernet.Load (packets/sec)` | packets/s | same packet: 1.0 then 0.0 |
| `Ethernet.Load (bits)` | bits | same: size-of-payload then 0.0 (payload = higher layer packet size before encapsulation/padding) |
| `Ethernet.Load (bits/sec)` | bits/s | same |
| `Ethernet.Traffic Received (packets)`, `(packets/sec)`, `(bits)`, `(bits/sec)` | | each frame accepted on reception: 1/size then 0.0; in a station the size is the decapsulated payload size; in a bridge port it is the whole frame size. Extra 0.0 written again to `(bits/sec)` and `(packets/sec)`, **on a decapsulating reception only** - a bridge port relaying a data frame writes two rows, not three `[mac.c: the extra pair sits inside the decapsulation branch, beside the delay write, and not in the shared update helper]` |
| all eight of the above | | **flushed at the end of the run**: the shared update helper is run once more per group with an empty packet, so `(packets)` and `(packets/sec)` get a 1.0 and a 0.0 and `(bits)` and `(bits/sec)` two 0.0s, all at `t = duration` `[mac.c: an end-of-simulation procedure call registered in INIT]`. The coax MAC does **not** do this |
| `Ethernet.Collision Count` | count | 1.0 on entering `COLLISION` (first entry only) |
| `Ethernet.Delay (sec)` (local and global) | s | on every *decapsulating* reception - a station, and a bridge port that hands an STP/LACP frame up (section 5.7 step 5): `now - submit_time` (time the frame was built at the sending MAC) |
| `Ethernet.Transmission Attempts` | attempts | at successful end of transmission (`XMIT_LOW` in `TXEV_WAIT`): the attempt count of the frame |
| `Ethernet.Burst ON/OFF` | 0/1 | 0 at init; 1 when a burst starts; 0 when it ends |
| `Ethernet.Burst Duration (sec)` | s | at burst end: `now - burst_start_time` |
| `Ethernet.Burst Size (packets)` | packets | at burst end: packets sent in the burst |

Bridge-port MACs register the same statistics and write the delay for exactly the frames they
decapsulate, i.e. one sample per received BPDU or LACPDU; for a data frame they write only the
`Traffic Received` statistics, with the full frame size. A MAC whose transmitter has no link
(`Not Connected`) registers no statistics at all: the studied `INIT` enter executive calls
`ethernet_mac_stat_init` only on the connected branch. **[corrected 2026-12-09: the first draft
said bridge-port MACs never write delay statistics, which contradicts section 5.7 step 5 and the
unconditional write inside the decapsulation branch of the real model.]** Background-utilization ("bgutil") traffic modifies the load/throughput writes (section 5.10); with no bgutil demands only the explicit pattern above applies.

### 5.4 Initialisation sequence (states `INIT` -> `START` -> `TX_WAIT`|`FDX`|`UNCONNECTED`) `[mac.c]`

`INIT` enter:
1. Find the point-to-point transmitter on output stream 0 (fatal if missing). If the transmitter has no duplex link, mode := `Not Connected` and skip everything else (the MAC still registers so a bridge can see the port).
2. Register in the process registry (`protocol="mac"`, `mac_type="eth_hub"`, `module objid`); read `MAC Parameters`: `Promiscuous Mode`, `Operational Mode`; create the SAR reassembly buffer; read channel `data rate`; derive slot time, speed class and frame-burst usability (10 Gbps forces full duplex and rewrites the attribute, logging it); initialise `frame_burst_status := Off`, `mac_port_of_a_bridge_switch_node := false`, `burst_end_time := 0`; create the `eth_mac_ind` ICI; `last_time_channel_became_free := -2 * IFG`; `end_of_gap_time := -1`; register statistics; `hub_busy := -1` (a hub overwrites this with 0 during its own init: that is how the MAC learns it is on a hub); publish `auto address handle`.
3. Schedule a self interrupt at the current time (lets every MAC register before addresses are resolved).

`INIT` exit (first self interrupt): read `Address`, run auto-address resolution, `my_address := resolved value`.
Transition: `UNCONNECTED` -> state `UNCONNECTED` (absorbing; any arriving packet is destroyed); else -> `START`.

`START` enter: discover gateway membership; `next_transmission := 0`; `time_def_chng := 0`; at 1 Gbps read `Frame Bursting`: bursting is used only if enabled AND half duplex; discover IPX and `mac_if` neighbours and their stream indices; publish `hl_stream`, `mac_if_objid`; determine transceiver streams (the out-stream whose destination index is 0 and is not a higher-layer stream, and the in-stream whose source index is 0); schedule another self interrupt.

`START` exit:
1. If a `protocol="bridge"` process exists in the node: `mac_port_of_a_bridge_switch_node := true`.
2. `connected_to_hub := (hub_busy == -1 ? not-on-hub : on-hub)`.
3. Consistency rules: on a hub with Full Duplex configured -> 10 Gbps: fatal error; otherwise silently switch to Half Duplex (attribute rewritten). Not on a hub: look at the neighbour MAC through transmitter -> receiver -> module. If the neighbour has `MAC Parameters`: if its `Operational Mode` differs, log a mismatch and, if we are Half Duplex, switch ourselves to Full Duplex (the neighbour does the same when it gets here, so both end full duplex). If still half duplex, warn (log) when the link propagation delay exceeds 512/bit_rate (or 4096/bit_rate at 1 Gbps). If the neighbour has no `MAC Parameters` but a SITL gateway record: force Full Duplex. Otherwise (unknown neighbour): log only.
4. Full duplex: disable rising/falling edge triggers on all incoming statistic wires (no stat interrupts in FDX).
5. Publish `operation_mode`, `link_speed`, re-read `Address`, publish `address`; bridge-port MACs mark their address as an invalid destination; parse `pkt_capture_mode`.

Transition: `FULL_DUPLEX` -> `FDX`, else -> `TX_WAIT`.

Ordering requirement for 1:1 `[mac.c]` `[hub.m]`: the hub writes `hub_busy=0` into each client MAC in its `init` exit (its first time-0 self interrupt), and the MAC reads `hub_busy` in `START` exit (its second time-0 self interrupt). Both processes schedule a self interrupt "for now" from begsim and again from the first self interrupt, so with FIFO ordering of equal-time events every first-generation self interrupt (of all modules) runs before every second-generation one, whatever the module order. The hub's `init2` exit (second generation) enters `dfr_off`, which at time 0 schedules a `Deference_Off` remote interrupt *at time 0* to every client MAC (third generation); it reaches the MAC in `TX_WAIT`, where `process_interrupts` merely caches the code. Note that `INIT` exit and its transition do not test the interrupt type (any interrupt moves the MAC on and resolves the address), so this generation order is what keeps the MAC state machine correct. Our kernel must guarantee: begsim interrupts of all modules run before any time-0 self interrupt, and same-time interrupts run FIFO in scheduling order (the (time, priority, source, sequence) key gives this when priorities are equal).

### 5.5 State table (half-duplex machine) `[mac.c]`

Legend: F = forced (no wait), U = unforced (waits for an interrupt). "exit" code runs when the next interrupt arrives.

| # | State | Kind | Enter actions | Exit actions | Transitions (evaluated in order; first true wins) |
|---|---|---|---|---|---|
| 0 | `INIT` | U | section 5.4 | resolve address | `UNCONNECTED` -> 12; else -> 11 `START` |
| 11 | `START` | U | section 5.4 | section 5.4 | `!FULL_DUPLEX` -> 1 `TX_WAIT`; `FULL_DUPLEX` -> 10 `FDX` |
| 12 | `UNCONNECTED` | U | trace only | destroy any arriving packet | default -> 12 |
| 1 | `TX_WAIT` | U | none | `process_interrupts(no IFG timer)` | `FRAME_ARRIVAL && !QUEUE_EMPTY` -> 2 `FRM_START`; default -> 1 |
| 2 | `FRM_START` | F | `current_frame := dequeue head of subqueue 0` (fatal if empty); `attempts := 0`; `tx_comp_status := OK` | none | `DEFERENCE_OFF \|\| BURST_MODE_ON` -> 4 `TX_START`; default -> 3 `DEF_WAIT` |
| 3 | `DEF_WAIT` | U | not on hub and receiver idle: schedule IFG-end self interrupt (section 5.6) | `process_interrupts(set IFG timer = true)` | `DEFERENCE_LOW` -> 4 `TX_START`; default -> 3 |
| 4 | `TX_START` | F | copy of `current_frame` is sent: `attempts++`; `frame_start_time := now`; at 1 Gbps with burst off, pad copy to 4096 bits if smaller (carrier extension); if burst on: send copy delayed by IFG; else send immediately and, if bursting is usable, `burst_start_time := now`, `burst_end_time := now + BURST_LENGTH`, `packets_bursted := 0` | none | default -> 5 `TXEV_WAIT` |
| 5 | `TXEV_WAIT` | U | none | `process_interrupts(false)`; if `XMIT_LOW`: write `Transmission Attempts := attempts`; `last_time_channel_became_free := now` | `COLL_DET_HIGH` / action `SET_ENTRY` -> 6 `COLLISION`; `XMIT_LOW` -> 9 `FRM_END`; default -> 5 |
| 6 | `COLLISION` | U | first entry only (`reentry==0`): `Collision Count += 1`; schedule `Jam_Over` self interrupt at `now + 32/bit_rate`; `frag_time := now - frame_start_time`. Always: `frame_burst_status := Off` | `process_interrupts(false)` | `JAM_END` -> 7 `TX_ABORT`; default / `SET_REENTRY` -> 6 |
| 7 | `TX_ABORT` | F | issue `abort` command to transmitter channel 0 (warning if it fails); `frag_time > slot_time` -> status late collision; else `attempts >= 16` -> excessive collisions (+ log); else retransmit pending. `last_time_channel_became_free := now` | none | `EXCESS_COL \|\| LATE_COL` -> 9 `FRM_END`; default / `SET_ENTRY` -> 8 `BACKOFF` |
| 8 | `BACKOFF` | U | first entry only: `attempts==1` -> `max_backoff := 2`; else if `attempts <= 10` -> `max_backoff *= 2`; `slots := floor(uniform(0, max_backoff))`; schedule `Backoff_Over` at `now + slots * slot_time` | `process_interrupts(false)` | `BACKOFF_END && DEFERENCE_OFF` -> 4 `TX_START`; `BACKOFF_END && DEFERENCE_ON` -> 3 `DEF_WAIT`; default / `SET_REENTRY` -> 8 |
| 9 | `FRM_END` | F | destroy `current_frame`; frame-burst bookkeeping (section 5.8) | none | `QUEUE_EMPTY` -> 1 `TX_WAIT`; default -> 2 `FRM_START` |
| 10 | `FDX` | U | none | full-duplex handler (section 5.9) | default -> 10 |

Transition conditions `[mac.c]`:
- `FRAME_ARRIVAL`: stream interrupt from the higher layer or IPX stream.
- `QUEUE_EMPTY`: subqueue 0 empty.
- `DEFERENCE_ON/OFF`: on a hub: `(hub_busy==1 && time_def_chng <= now) || (hub_busy==0 && time_def_chng > now)`; not on a hub: receiver statwire > 0 (channel busy) OR `now < last_time_channel_became_free + IFG`.
- `DEFERENCE_LOW` (just became off): on a hub: remote interrupt with code `Deference_Off` and `DEFERENCE_ON` false; not on a hub: self interrupt with code `Intframe_Gap_Off`.
- `COLL_DET_HIGH`: on a hub: remote interrupt code `Collision_On`; not on a hub: stat interrupt on the receiver-busy wire with value 1.0 (receiving while transmitting).
- `XMIT_LOW`: stat interrupt on the transmitter-busy wire with value 0.0.
- `JAM_END`, `BACKOFF_END`: self interrupts with the matching codes.

Note the backoff uses `(int) uniform(max_backoff)`: slots are uniform over `{0, ..., max_backoff-1}` with `max_backoff = 2^min(attempts, 10)` (`[mac.c]`, and 802.3 says `0 <= r < 2^k`, `k = min(n,10)` `[IEEE]`). The random number comes from the kernel's default distribution stream.

`process_interrupts(set_ifg_timer)` (common exit code) `[mac.c]`:
- stream interrupt: from higher layer/IPX -> `accept_from_llc` (section 5.7); else -> `accept_from_phys` (section 5.7).
- stat interrupt: if receiver-busy fell to 0.0: `last_time_channel_became_free := now`; if `set_ifg_timer` and not on a hub: schedule the IFG-end interrupt, except at 1 Gbps when the neighbour MAC's `frame_burst_status` (read directly from the neighbour's state) is `On`.
- other interrupts: cache `intrpt_code`.

### 5.6 Interframe-gap timer (direct half-duplex connection, no hub) `[mac.c]`

`schedule_ifg_end()`: if an IFG-end event is still pending (`end_of_gap_time >= now` and event valid): if it is already scheduled for exactly `last_time_channel_became_free + IFG`, do nothing; otherwise cancel it. Then `end_of_gap_time := max(now, last_time_channel_became_free + IFG)` and schedule a self interrupt `Intframe_Gap_Off` at that time. Only one such event may be outstanding.

### 5.7 Receive and transmit paths `[mac.c]`

`accept_from_phys` (frame from receiver):
1. Read `fields` (fatal if missing) and extract `data` (fatal if absent).
2. If not a bridge port: set ICI `vlan_id` := tag VID if tagged else 0. If the payload is a SAR segment, insert into the reassembly buffer; if no packet is complete yet, destroy the frame and stop.
3. Acceptance decision, in this order: dst == my address or my aggregation-group address -> accept; dst is an active HSRP virtual MAC of this node -> accept; promiscuous and `last_sent_mac_id != my id` -> accept, except that a non-bridge promiscuous node (one-armed router) refuses STP BPDUs (type 1); dst is -1, -3 or an IP/IPv6 multicast MAC and `last_sent_mac_id != my id` -> accept; otherwise destroy frame and payload (record "Incomplete (Packet destined to another MAC)" if route recording is on) and stop.
4. Fill `eth_mac_ind`: `src_addr`, `dest_addr`, `protocol_type` := `fields.type`.
5. Decapsulate when: not a bridge port, OR type == 1 (STP) with dst != -4, OR type == 2 (LACP). Then write Traffic Received statistics with the payload size, write `Delay` = `now - submit_time` (local+global), destroy the Ethernet frame and deliver the payload. Otherwise (bridge port, data or PVST frame): put `data` back, deliver the whole Ethernet frame, write Traffic Received with the full frame size, no delay statistic.
6. Install the ICI; if not a bridge port and type is IPX: send to the IPX stream if present, else destroy; else send to the higher-layer stream.

`accept_from_llc` (packet from higher layer; ICI mandatory, fatal otherwise):
1. `protocol_type` from ICI if present; VLAN: `vlan_id` field != 0 -> create tag {VID}; else `vlan_tag` pointer if present.
2. Write Load statistics with the packet size.
3. If the packet format is not `ethernet_v2`: if size > 12000 bits: destroy (one log per MAC) and stop; create an `ethernet_v2` frame, set `tag` if any, create `fields` with `submit_time := now`, put the packet in `data`. Else (already an Ethernet frame, i.e. bridge port forwarding): reuse it and its `fields`.
4. `fields.dst_addr := ICI.dest_addr` (fatal if absent). Source: if `ICI.src_mac_addr != -1` use it (and cache `hsrp_info`); else if not promiscuous -> `my_address`; else if bridge port -> `ICI.src_addr`; else `my_address`.
5. `fields.type := protocol_type`; `fields.last_sent_mac_id := my id`; store `fields`.
6. Pad total size to 576 bits if smaller.
7. Full duplex: if subqueue 0 empty and `now >= next_transmission - 1e-12`: send now (`fdx_send`); else enqueue at tail and, if the queue was empty, schedule `Tx_End` at `next_transmission`. Half duplex: enqueue at tail (insertion failure -> log + destroy).

`fdx_send(frame)`: `tx_delay := size / bit_rate`; `next_transmission := now + tx_delay + IFG`; send to the transceiver stream `[mac.c]`.

### 5.8 Frame bursting (1 Gbps, half duplex, `Frame Bursting = Enabled`) `[mac.c]`

- Burst usability decided at `START`. `TX_START` of the first frame records `burst_start_time`/`burst_end_time = start + 65536/bit_rate` and sends the frame with carrier extension padding to 4096 bits if needed.
- `FRM_END`: if usable and queue not empty and `burst_end_time > now + IFG`: burst status := On (statistic `Burst ON/OFF := 1` on the transition), `packets_bursted++`. Otherwise if status was On: `packets_bursted++`, write `Burst ON/OFF := 0`, `Burst Duration := now - burst_start_time`, `Burst Size := packets_bursted`; status := Off.
- While On, `FRM_START` skips deference, `TX_START` sends the copy delayed by one IFG without carrier extension, and the hub/neighbour keeps deference asserted (hub: section 6; direct link: the neighbour reads our `frame_burst_status`).
- A collision turns bursting Off immediately.

### 5.9 Full-duplex handler (`FDX` exit) `[mac.c]`

- Stream interrupt from higher layer/IPX -> `accept_from_llc`; from receiver -> `accept_from_phys`.
- Self interrupt (`Tx_End`): dequeue head, `fdx_send`, and if the queue is still non-empty schedule the next `Tx_End` at the new `next_transmission`.
- Anything else ignored. Hence a full-duplex MAC is a FIFO server with service time `size/bit_rate + 96/bit_rate` per frame, no collisions, no deference.

### 5.10 Background utilisation hooks `[mac.c]`

When routed background traffic ("bgutil tracer" demands) exists, load/throughput statistics are augmented with synthetic samples spread over the interval since the last update (`oms_bgutil_*` helpers), only in full duplex. This is outside the Ethernet protocol; our implementation needs only the hook point (before writing each Load/Traffic Received sample) and may postpone bgutil to the traffic module.

### 5.11 Error and log events `[mac.c]` `[esup]`

Fatal (simulation ends): no transmitter on stream 0, no ICI with a higher-layer packet, missing `fields`/`data` on a received frame, >1 `mac_if` neighbour, >1 IPX neighbour, 10 Gbps on a hub or half duplex, queue head missing. Logged only: invalid link rate, 10 Gbps forced FDX, hub/direct mode mismatch, attempt limit exceeded (per packet id), insertion failure, large packet dropped (once), neighbour without MAC / invalid, propagation delay warnings, SITL mode change.

---

## 6. `ethernet_hub_v2` `[hub.m]`

### 6.1 Role and data

A hub keeps a table of clients (one per connected receiver): client node id, MAC module id, link id, statwire id, output stream index to the client, statwire index, link propagation delay, client MAC address, client type (`Station` or `Bridge`), and direct pointers to three state variables inside the client MAC: `hub_busy` (int), `time_def_chng` (double), `frame_burst_status`. OPNET writes those variables directly across modules (`op_ima_obj_svar_get`); our implementation must provide an equivalent shared-cell mechanism between hub and MAC on the same node pair (they are different nodes connected by a link). Determinism note: the write is synchronous at the hub's event time; the MAC reads it in its own transition tests.

Constants `[hub.m]`: `BROADCAST_ADDR -1`, `BRIDGE_BROADCAST_ADDR -2`, interframe spacing 9.6e-6 s (10 Mbps), 9.6e-7 (100 Mbps), 9.6e-8 (1000 Mbps); remote interrupt codes `EthC_Deference_Off` (0), `EthC_Collision_On` (1); minimum transmission (slot) time 512/rate or 4096/rate at 1 Gbps.

Simulation attribute `Eth Hub Optimization` (toggle, default `Disabled`) `[hub.m]` `[esup]`: Disabled = forward every good frame to every other port (real hub). Enabled = forward only to the port owning the destination address (or all ports whose client is a bridge/switch when the destination is unknown), and report collisions only to the involved clients.

### 6.2 State table

| State | Kind | What happens |
|---|---|---|
| `init` | U | register (`protocol="eth_hub"`); schedule self interrupt; statistics registered (`eth_hub_stat_init`) and initial samples `Utilization := 0.0`, `Collision Count := 0.0` written. Exit: for each connected receiver i: read channel `data rate` (must be 1e7/1e8/1e9, else fatal); the first sets `hub_bit_rate`, speed class and interframe spacing; any mismatch is fatal; `link_del := pipeline propagation delay of the link`; maintain the two largest link delays and compare `2*(max1+max2)` with the slot time -> log a warning if larger; find client node, type (process registry: another `eth_hub` -> fatal "hubs cannot be concatenated"; `bridge` -> client type Bridge; `lan_mac` (LLM) -> fatal; SITL gateway -> fatal); client MAC module := module attached to the client's transmitter; stream index := `dest stream` of the stream from receiver i; statwire index := `dest stat` of statwire i; obtain pointers and set client `hub_busy := 0`, `time_def_chng := 0.0`. `total_client_count := j`; `num_rx_busy := 0`; burst status Off |
| `init2` | U | schedule self interrupt; exit: read every client's `MAC Parameters.Address` into the table (addresses are final by now). Next state is `dfr_off` (not `wait`): at time 0 it sets every client's `hub_busy := 0`, `time_def_chng := 0` and sends `Deference_Off` remote interrupts at time 0 |
| `wait` | U | idle; on `RX_BUSY_HIGH` (statwire rose to 1.0): `time_busy_start := now`; write `Utilization := 1.0` |
| `dfr_on` | U | enter: `stat_index1 := which statwire`; if burst status Off: for every client `hub_busy := 1`, `time_def_chng := now + link_del(i)`; `num_rx_busy++`. Then waits: this is the "exactly one receiver busy" state |
| `pk_send` | U | enter (stream interrupt = frame fully received): write `Traffic Received (bits/sec)` size, `Traffic Forwarded (bits/sec)` size, `(packets/sec)` 1.0 each; read `fields.dst_addr`; for each client i with (`client_address == dst` or `client_address == -1` or `dst == -1` or `dst == -2` or optimization disabled) and `stream_index != arrival stream`: send a copy on stream i. If optimization is on and nothing was sent: send copies to every Bridge-type client except the arrival port. At 1 Gbps: `hub_frame_burst_status := frame_burst_status of the sending client`. Destroy the original. Write 0.0 to the four rate statistics. Then waits for the receiver-busy falling edge |
| `collsn` | F | a second receiver went busy while one was busy: `num_rx_busy++`; `Collision Count += 1.0` twice (so the hub's count equals the sum of the stations' counts); `stat_index2 := which statwire`; schedule remote interrupt `Collision_On` at `now + link_del(i)` to each client MAC i (optimization on: only the two clients whose statwire index is `stat_index1`/`stat_index2`; off: all clients) |
| `dfr_off` | F | if burst status Off: for every client i: `hub_busy := 0`; `defer_time := (now == 0 ? 0 : now + link_del(i) + IFS)`; `time_def_chng := defer_time`; schedule remote interrupt `Deference_Off` at `defer_time` to client i. If entered via `RX_BUSY_LOW`: `Utilization := 0.0` (busy time = `now - time_busy_start`) |
| `hold` | U | waiting until all receivers are idle again after a collision. `RX_BUSY_HIGH`: `num_rx_busy++`, `Collision Count += 1.0`, with optimization: remote `Collision_On` after link delay to the client whose statwire rose. `RX_BUSY_LOW`: `num_rx_busy--` |
| `destroy` | F | a frame completed during/after a collision: write `Traffic Received (bits/sec)` size and `(packets/sec)` 1.0, then 0.0; destroy it |

Transitions `[hub.m]` (decoded from the binary transition records: source/destination state ids 22 `init`, 24 `wait`, 26 `dfr_on`, 28 `pk_send`, 30 `collsn`, 34 `dfr_off`, 36 `hold`, 38 `destroy`, 40 `init2`; conditions and executives are the literal strings; nothing inferred):

| Id | From | To | Condition / executive |
|---|---|---|---|
| tr_120 | `init` | `init2` | default (self interrupt) |
| tr_122 | `init2` | `dfr_off` | default (self interrupt) |
| tr_15 | `dfr_off` | `wait` | default |
| tr_1 | `wait` | `dfr_on` | `RX_BUSY_HIGH` |
| tr_3 | `dfr_on` | `pk_send` | `FRM_ARRVL` (stream interrupt: a frame was completely received) |
| tr_5 | `dfr_on` | `collsn` | `RX_BUSY_HIGH` / `SET_BURST_MODE_OFF` (a second receiver became busy) |
| tr_90 | `dfr_on` | `dfr_off` | `RX_BUSY_LOW` / `num_rx_busy--` (receiver idle without a frame: damaged by the error model) |
| tr_31 | `pk_send` | `dfr_off` | `RX_BUSY_LOW` / `num_rx_busy--` |
| tr_30 | `collsn` | `hold` | default |
| tr_54 | `hold` | `hold` | `RX_BUSY_HIGH` |
| tr_60 | `hold` | `hold` | `RX_BUSY_LOW && num_rx_busy > 0` |
| tr_59 | `hold` | `dfr_off` | `RX_BUSY_LOW && num_rx_busy == 0` |
| tr_61 | `hold` | `destroy` | `FRM_ARRVL` |
| tr_62 | `destroy` | `hold` | default |

Unforced states: `init`, `init2`, `wait`, `dfr_on`, `pk_send`, `hold`. Forced: `dfr_off`, `collsn`, `destroy`.

Kernel/pipeline requirement derived from this graph: at the end of a reception the point-to-point receiver must deliver the packet (stream interrupt, `FRM_ARRVL`) *before* its `busy` statistic falls to 0 (stat interrupt, `RX_BUSY_LOW`). `wait` has no transition for `FRM_ARRVL` or `RX_BUSY_LOW`, and `dfr_on` has none for a stream interrupt after the falling edge, so the reverse order would be an "unexpected interrupt" FSM error in OPNET `[hub.m]` `[inferred from the graph]`. The same order lets a MAC's `TXEV_WAIT` see `XMIT_LOW` only after the transmitter has finished.

Interpretation for implementers: the hub turns deference ON for every client the moment any receiver starts receiving (the clients see it after their own link delay), and OFF one link delay plus one IFS after the last receiver goes idle. A collision is declared when a second receiver becomes busy while the first is still busy; colliding MACs are told after their link delay and then abort/jam/backoff themselves. The hub never queues.

### 6.3 Statistics `[hub.m]` `[nd:hub]`

| Name | Capture mode (node model) | When |
|---|---|---|
| `Ethernet.Traffic Received (bits/sec)`, `(packets/sec)` | bucket, sum/time | every completed frame (also collided ones in `destroy`) |
| `Ethernet.Traffic Forwarded (bits/sec)`, `(packets/sec)` | bucket, sum/time | every frame forwarded in `pk_send` |
| `Ethernet.Utilization` | bucket, time average | 1.0 when a receiver goes busy from idle, 0.0 when the hub goes idle |
| `Ethernet.Collision Count` | bucket, sum | +2 per collision in `collsn`, +1 per extra receiver in `hold` |

---

## 7. `ethernet_mac_interface` and `eth_sink_v2`

### 7.1 `ethernet_mac_interface` `[macif.m]`

Attributes: `low dest address` and `high dest address` (integer; symbolic values `Minimum Dest Address` / `Maximum Dest Address` = -2 and `Broadcast` = -1). Default is the symbolic min/max (random destination among all valid destinations).

States: `init` (register `location="mac_if"`, create and permanently install a `mac_request` ICI, self interrupt) -> `init2`/`wait` (self interrupt; exit: find the single `protocol="mac"` process in the node, fatal if 0 or >1; read its `module objid`, `address`, `auto address handle`; find stream indices to/from the MAC; validate the destination range: both -1 means broadcast, one -1 is fatal, high < low (and high >= 0) resets the range to min/max with a warning, an explicit single address must exist and be a valid destination) -> `idle` (U).
`idle` exit: get the packet; `APPL_LAYER_PKT_ARRVL` (stream != from MAC) -> `appl layer arrival`: pick a destination: if a range is configured, draw from `[low_index, high_index]` of the address array; else if a fixed/broadcast destination, use it; repeat up to 1024 times while the draw equals our own address (then fatal). If the draw is "uninitialised" destroy the packet; else set `dest_addr` in the ICI and send on the stream to the MAC. `MAC_LAYER_PKT_ARRVL` -> `mac layer arrival`: send on stream 0 to the application. Both return to `idle`.

### 7.2 `eth_sink_v2` `[sink.m]`

Two states, `Init` and `DISCARD`, joined by the transitions `t2` and `tr_4`, both guarded by `PK_ARRIVAL`. `Init` carries no code at all, only the two comments that the process must not be given a begsim or an endsim interrupt. The packet is taken and destroyed in `DISCARD`'s **exit** executive (`op_pk_get (op_intrpt_strm ())`, `op_pk_destroy`). Because an unforced state's exit executive runs on the *next* interrupt, the real sink reads each packet one arrival late and holds the last one until the end of the run; as it only destroys them, nothing observable depends on it. **[corrected 2026-12-09: the first draft said "single state DISCARD".]**

---

## 8. Bus Ethernet (`ethcoax`) `[coaxmac.m]` `[defer.m]`

Only an outline; the duplex `ethernet_mac_v2` above is the primary model for wave 3.

- `eth_mac_v2` (ethcoax) statistic shapes, which differ from the `Ethernet.*` table above and are
  the subject of issue E-V5 in `sim/docs/ethernet.md` `[coax mac.c]`:
  `Ethcoax.Load` is a **level held for the frame's time on the wire**, not an impulse - the rising
  edge (1.0 / size-of-payload, on all four variants) is written when the MAC accepts the payload
  from its higher layer, and the falling edge (0.0) is written in state `FRM_END`, on the two
  per-second variants only. `FRM_END` is reached once per frame, after a successful transmission
  and after a frame the attempt limit or a late collision discarded, so there is exactly one
  falling edge per rising edge. The cumulative `(packets)` and `(bits)` therefore carry **one row
  per frame**. `Ethcoax.Traffic Received` is an impulse: the value on all four variants and a 0.0
  on the two per-second ones, all at the same instant - again one row per frame on the cumulative
  pair. Neither group is flushed at the end of the run.
- `eth_mac_v2` (ethcoax): same constants (`ATTEMPT_LIMIT 16`, `BACKOFF_LIMIT 10`, `SLOT_TIME 512/bit_rate`, `JAM_SIZE 32`, `MIN_FRAME_SIZE 512`, `PREAMBLE 64`, `MAX_DATA_SIZE 12000`), same state names (`INIT, TX_WAIT, FRM_START, DEF_WAIT, TX_START, TXEV_WAIT, COLLISION, TX_ABORT, BACKOFF, FRM_END`), fixed streams (0 = bus transceivers, 1 = higher layer), three input statistic wires (0 deference, 1 collision detect, 2 transmitting) and one output statistic (`frame waiting`). Deference and collision are read from statistic wires driven by the bus receiver and by the `eth_defer_v2` process. Statistics are named `Ethcoax.*` (`Load` and `Traffic Received` in the four packet/bit variants, `Collision Count`, `Delay (sec)`, `Transmission Attempts`, `Frame Waiting`) - twelve names, and no `Ethcoax.Burst *`: frame bursting is a 1000BaseX feature and the coax MAC runs at 10 Mbps. Attributes `MAC Parameters`: `Address`, `Promiscuous Mode`.
- `eth_defer_v2`: inputs `frame waiting` (instat 0) and `carrier sense` (instat 1, from the bus receiver), output `deference` (outstat 0). Seven states - `INIT`, `DEF_OFF`, `FRM_WAIT`, `BSY_WAIT`, `DEF_ON`, `FREE_WAIT`, `SPACING` - and thirteen transitions, with no begin-simulation interrupt: deference := 1 when the channel becomes busy with nothing waiting; when it becomes free, time `INTERFRAME_SPACING 9.6e-6` and then decide again on the two wire levels, lowering deference when a frame is waiting OR the channel is free. A frame arriving while the channel is free passes immediately. Statistic: cumulative deference time, as a running total.
- Bus pipeline (`dbu_*`) `[ps:dbu]`: `dbu_txdel` = size/rate; `dbu_propdel` = per-unit `delay` attribute x tap distance; `dbu_coll` increments `OPC_TDA_BU_NUM_COLLS` on both packets when a new transmission starts before the previous one's end-of-reception; `dbu_ecc` rejects a packet if it had any collision or node failure, else accepts if `errors/length <= ecc threshold`; `dbu_closure` = always true; `dbu_error` = same binomial draw as `dpt_error`.

---

## 9. Links and transceiver pipeline

### 9.1 Ethernet link models `[lk:*]`

| Model | `data rate` | Interface type | Notes |
|---|---|---|---|
| `10BaseT_adv` | 10 Mbps (`ethernet_data_rate` symbol set) | `ethernet:10BaseT` | may connect station, hub, bridge, switch, LAN; never hub-to-hub |
| `100BaseT_adv` | 100 Mbps | `ethernet:100BaseT` | same |
| `1000BaseX_adv` | 1000 Mbps | `ethernet:1000BaseX` | same |
| `10Gbps_Ethernet_adv` | 10 Gbps | `ethernet:1000BaseX` (sic) | full duplex only; no hubs |

Common attributes (all four): `delay` default `Distance Based`; `Propagation Speed` (m/s, default `Minimum Propagation Velocity`; the symbol set also lists `Speed of Light` and its variants in glass, water, air, ice, thin coax and twisted pair); `ber` default 0; `ecc model` = `ecc_zero_err_bgutil`; `error model` = `error_zero_err`; `propdel model` = `dpt_propdel_bgutil`; `txdel model` = `eth_hub_txdel_bgutil`; `closure model` `NONE`; `coll model` `NONE`; `channel count` 1; `packet formats` = `ethernet_v2`; `cost`, `financial cost 0.00`, `Traffic Information` (bgutil), `color`, `thickness`, `line style solid`, `arrowheads head and tail` `[lk:*]`. Decoded defaults `[lk:*]`: `Propagation Speed` = 175,500,000 m/s, displayed as `Minimum Propagation Velocity` (identical in all four link models); the other symbols are `Speed of Light` 300,000,000, glass 199,861,638, water 225,407,863, air 299,702,547, ice 228,849,204, thin coax 194,865,098, twisted pair 176,877,550 m/s. `delay` default is the symbol `Distance Based`, which the propagation stage recognises as the sentinel value 1e15 s `[ps:dpt_propdel]` (the link file stores only the symbol name; the number comes from the stage source).

### 9.2 Pipeline stage semantics (point-to-point) `[ps:*]`

Order of stages per transmitted packet (OPNET point-to-point link pipeline): txdel -> propdel -> error -> ecc; a receiver "busy" statistic is 1 from first-bit arrival to last-bit arrival `[notes]` `[inferred from stat wiring]`.

| Stage | Formula / behaviour |
|---|---|
| `dpt_txdel` / `dpt_txdel_bgutil` | `tx_delay = total_size_bits / channel data rate`; bgutil variant additionally computes a background delay from the channel's background utilisation (0 with no demands) and appends `"node,link"` to the route record |
| `eth_hub_txdel_bgutil` | named as `txdel model` by all four Ethernet link models, but no `.ps.c` of that name exists in either extracted model tree nor anywhere under the Windows install directory (recursive `dir` search), so it ships precompiled. Assumed identical to `dpt_txdel_bgutil` (`total size / data rate`); every timing formula in the MAC (`fdx_send`, `TXEV_WAIT` end via the transmitter busy wire, hub `min_tx_delay`) is consistent with exactly that `[inferred]` |
| `dpt_propdel` / `dpt_propdel_bgutil` | `prop_delay = link.delay`, unless `delay == Distance Based (1e15)` in which case `distance(tx node, rx node) / Propagation Speed` where distance is the 3-D Euclidean distance of the node `geo_x/geo_y/geo_z` positions (metres), result cached back into the link's `delay` attribute; the bgutil variant caches per channel |
| `dpt_error` | number of bit errors drawn from Binomial(n = size, p = ber) by inverse CDF with one uniform draw; `ber == 0` -> 0 errors; `ber >= 1` -> all bits; `ber > 0.5` is mirrored |
| `error_zero_err` (default for Ethernet) | 0 errors always |
| `dpt_ecc` | accept iff no node failure flag and `errors / size <= receiver "ecc threshold"` (size 0 always accepted) |
| `ecc_zero_err(_bgutil)` (default for Ethernet) | accept unless node-failure flag |
| `txdel_zero`, `propdel_zero` | 0 |

So with default Ethernet links: frames are never corrupted; the only loss mechanisms are collisions (HDX), excessive/late collisions, queue insertion failure, bridge filtering, ARP queue overflow and payload > 12000 bits.

---

## 10. Bridge / switch: `bridge_dispatch_v2` `[disp.c]` `[disp.m]`

### 10.1 States

| State | Kind | Action |
|---|---|---|
| `register` | U | register `protocol="bridge"`; self interrupt |
| `wait` | U | self interrupt (let MACs initialise) |
| `init` | U (self interrupt) | exit: full configuration parsing (10.2-10.4), port map, statistics |
| `spawn` | U (self interrupt) | exit: finalise bridge ID if no port MAC address was configured; install module-wide shared memory {general, port map, port states}; create `bridge_mac_relay_entity_v2` and invoke it with the RSM address; create the BPE: `bridge_protocol_entity` (STP/RSTP, shared VLAN learning), or `mst_bpe` when VLAN scheme is port-based and creation mode `Multiple` with RSTP (else log and fall back to `bridge_protocol_entity` + SVL), or `bridge_protocol_entity` + one `pvst_bpe` per VLAN having at least one port when mode is `Per-VLAN` (requires STP; RSTP is downgraded with a log); spawn `lacp_l2` if any connected Ethernet port has LACP or PAgP; invoke LACP first, then the BPE(s) |
| `idle` | U | exit: handle one interrupt (10.5); default -> `idle` |

### 10.2 Attributes: `Bridge Configuration` (compound, one row) `[disp.m]` `[disp.c]`

| Attribute | Type | Default | Meaning / validation |
|---|---|---|---|
| `Priority` | integer 0..65535 | 32768 | bridge priority, top 16 bits of the bridge ID |
| `Spanning Tree Protocol` | enum `STP (802.1D)`=0, `RSTP (802.1w)`=2 | `RSTP (802.1w)` | |
| `BPDU Service Rate` | packets/s | 100000 | fatal if <= 0; BPDU service time = 1/rate |
| `Packet Service Rate` | packets/s | 500000 | fatal if <= 0; relay service time = 1/rate |
| `Timers.Maximum Age` | s | 20.0 | fatal if <= 0 (recommended range 6-40) |
| `Timers.Forward Delay` | s | 15.0 | fatal if <= 0 (4-30) |
| `Timers.Hello Interval` | s | 2.0 | fatal if <= 0 (1-10) |
| `Timers.Aging Time` | s | 300.0 | filtering database aging; fatal if <= 0 (10-1e6) |
| `Timers.Maximum Hops` | integer | (MSTP only) | region radius |
| hold time | constant | 1.0 s | `bridge_hold_time`, not an attribute |
| `QoS Parameters.QoS Support` | toggle | Disabled | enables output-port queues (section 11.5) |
| `QoS Parameters.Default Port QoS Scheme` | enum Strict Priority / WRR / MWRR / WRR with LLQ / MWRR with LLQ | MWRR | |
| `VLAN Configuration.Scheme` | `No VLANs` / `Port-Based VLAN` | `No VLANs` | |
| `VLAN Configuration.Spanning Tree Creation Mode` | `Multiple` / `Shared` / `Per-VLAN` | `Shared` | |
| `VLAN Configuration.Supported VLANs` | table (`Identifier (VID)`, `Name`, per-VLAN timers which have no DES effect) | VLAN 1 `default` | |
| `LACP System Priority` | integer | | |

Switch Sim Efficiency override (section 14): when enabled, `Maximum Age := 1e100`, `Hello Interval := 1e100`, `Forward Delay := 2.0`; `Aging Time` is still read but relay aging is effectively disabled via the sim-efficiency flag. The three timer attributes are then neither read nor range-checked - the parser reads them only in the `else` arm - so a scenario that leaves one of them at 0 is fatal only with sim efficiency disabled. `BPDU Service Rate`, `Packet Service Rate` and `Aging Time` are validated unconditionally.

Vendor: if the node's self-description says `Vendor = "Cisco Systems"` the bridge is a `Cisco_Switch`, else `Generic_Switch` (affects bridge address choice and port-group handling) `[disp.c]`.

### 10.3 Attributes: `Port Configuration` (one row per port/stream) `[disp.m]` `[disp.c]` `[nd:switch]`

| Attribute | Default | Meaning |
|---|---|---|
| `Name` | `P<n>` | port name (switch node sets P0..P3) |
| `Status` | Enabled | administrative status; a disabled port is `DISABLED` for STP |
| `Operational Status` | Infer (Up/Down/Infer) | imported operational state; `Down` makes the port inactive |
| `MAC Address` | Not Configured | explicit port MAC (used for bridge address selection) |
| `Priority` | 128 | port priority (0..255) |
| `Cost` | Link Speed Based (-1) | path cost 1..65535, or computed (10.4) |
| `Fast Start Mode` | Default (Disabled=0, Enabled=1, Default=2) | RSTP adminEdge: `Default` = assume edge until a BPDU arrives; `Enabled` = same plus a log when demoted; `Disabled` = never edge. Note: the `ethernet<N>_switch_adv` node models write `Fast Start Mode = Disabled` into the port rows **P1..P(N-1)** and leave **P0** at the process default (`Default`), verified for N = 4, 8, 32, 64, 128; the 16-port switch model carries no override at all, and the `ethernet<N>_bridge_adv` models carry none either, so all of their ports are edge ports until a BPDU arrives `[nd:switch]` `[nd:bridge]` |
| `Link Type` | Auto Detect (Point-to-Point=1, Shared=2) | RSTP operPointToPointMAC; auto = full duplex MAC => point-to-point |
| `VLAN Parameters.Port Type` | Not Configured (Access=0, Trunk=1, Hybrid=2, Negotiation=3) | |
| `VLAN Parameters.Port VLAN Identifier (PVID)` | Not Configured | |
| `VLAN Parameters.Supported VLANs` | table of (`Identifier (VID)`, `Tagging` default `Send Untagged`, `Priority`, `Cost`) | per-VLAN membership |
| `VLAN Parameters.Trunk Negotiation Parameters.Mode` | | On/Off/Desirable/Auto/Nonegotiate; `Auto` or `Off` makes a negotiation port an access port |
| `Port Grouping Parameters.Aggregation Protocol` | None (LACP=1, PAgP=2) | |
| `QoS Parameters.Port User Priority`, queue table | | section 11.5 |

### 10.4 Port map, costs, bridge identifier `[disp.c]`

- Port discovery: for each stream index `n` of the queue module find the MAC module behind it (fatal if none); from the registry read its `mac_type`: `eth_coax` -> Ethernet, tap-connected; `eth_hub` -> Ethernet, duplex-connected; `fddi`, `tr`, `wireless_lan`, `tdma`; `arp` -> "no MAC" (port to an RSM routing module, IP-connected). A MAC that did not register is an unconnected port. A port with two links is fatal.
- Connected ports get `mapped_port` numbers 1..N packed in stream order (unconnected ports: `STBC_PORT_NOT_USED`); `num_ports` := number of used ports; more than 255 used ports is fatal (8-bit port number).
- Port path cost when `Cost == Link Speed Based`: Ethernet/Token Ring by link `data rate`: 4 Mbps -> 250, 10 Mbps -> 100, 16 Mbps -> 62, 100 Mbps -> 19, 1 Gbps -> 4, otherwise `(int)(100 / 5^(log10(rate / 1e7)))` (C truncation towards zero) clamped to [1, 65535]; FDDI 19; WLAN 500; TDMA 65535. The table values are the 802.1D-1998 recommendations (not the 802.1t 20000-based scale). For 10 Gbps the formula yields `100 / 125 = 0.8`, truncated to 0 and clamped to the minimum, so a 10 Gbps port costs **1** `[disp.c]` `[bhdr.h: min/max path cost 1/65535]`.
- Bridge address: if any port has a configured `MAC Address`: generic switch uses the lowest-numbered configured port's address; Cisco uses the numerically smallest configured address; duplicates across the network are fatal. Otherwise take the first connected port's MAC-layer address `a` and use `a + 0x0000FFFF00000000` (the 16 "unknown OUI" bits set to make auto-addressed bridges lose root elections against configured ones); if that is already taken try the next port; last resort: count down from `2^48 - 1`. `bridge_id = priority << 48 | address`. Uniqueness is tracked in a global open-addressing hash table sized `2 * bridges + 1`.
- RSTP per-port config created when STP version is RSTP: `admin_edge` from `Fast Start Mode`, `oper_ptp_mac` from `Link Type` or the MAC's *derived* `operation_mode` (the registry record / `effective operational mode`, after the duplex-consistency rules of section 5.4 step 3 have downgraded a hub-attached or half-duplex-neighbour MAC - not the configured `MAC Parameters.Operational Mode`; full duplex => ptp), `tx_count 0`, `protocol_migration_time`, `recent_root_time`, `recent_backup_time`, `root_forward_expiry_time = +inf`, `tc_time` `[bhdr.h]` `[disp.c]`.

### 10.5 Accepting and dispatching a frame (`idle` exit) `[disp.c]`

Stream interrupt (frame from a port MAC, or from the RSM/IP module, or via LACP invocation):
1. Drop (and count `Bridge.Traffic Dropped (packets)` local + global) if the input port is inactive, or if the ICI is missing (fatal), or if `dest_addr == -3` (LACP PDU on a port not running LACP), or a PVST BPDU fails VLAN ingress.
2. From the ICI read `src_addr`, `dest_addr`, `protocol_type` (fatal if absent). Write `Bridge.Traffic Received (bits/sec)` (frame size then 0.0) and `(packets/sec)` (1.0 then 0.0). From the RSM module instead write `RSM.Traffic Sent (bits/sec|packets/sec)` and set `src_addr := RSM address` (or the HSRP virtual MAC).
3. Build `serviced_pkt_info` {src, dest, protocol_type, port_no (mapped), in_strm, time stamp, HSRP info, pvid (port PVID, or the VLAN id from the RSM ICI), user_priority (QoS only: from tag, from IP precedence `tos >> 5` when configured, else the port's `Port User Priority`; 0 otherwise)}; attach it as a `bridge_indication` ICI to the packet.
4. Classify: `dest_addr == -2`, or `-4` on a VLAN-aware node in `Per-VLAN` mode -> BPDU; else data.
5. BPDU: `-4` goes to the per-VLAN PVST list/process; otherwise insert into subqueue 0 and invoke the BPE if its busy flag is 0 (else it will be picked up when the BPE finishes). Data: optional packet-analyzer copy; insert into subqueue 1 and invoke the relay entity if free. Insertion failures destroy the frame and count it as dropped; successful insertions write 0.0 to the drop statistics.

Fail/Recover interrupts (link failure/recovery of a port): with LACP, LACP is invoked first; then the port state is set to `BLOCKING` on recovery and the BPE (and PVST processes) are invoked with the port number; without LACP, `stb_set_port_status_after_failrec`. Remote interrupts from LACP disable a port (BPE invoked). Endsim: close analyzer files, invoke the BPE to write the spanning-tree info file.

### 10.6 Statistics registered by dispatch `[disp.c]`: `Bridge.Traffic Dropped (packets)` (local and global), `Bridge.Traffic Received (bits/sec)`, `Bridge.Traffic Received (packets/sec)`, `RSM.Traffic Sent (bits/sec)`, `RSM.Traffic Sent (packets/sec)`.

---

## 11. Bridge / switch: `bridge_mac_relay_entity_v2` `[mre.c]` `[bsup.c]` `[bhdr.h]`

### 11.1 States

| State | Kind | Action |
|---|---|---|
| `init` | F | pointers to shared memory; `packet_service_time := 1 / Packet Service Rate`; register statistics; create `mac_request` and `eth_mac_ind`-style ICIs; parse per-port VLAN and QoS configuration when enabled; filtering database := 109 empty hash buckets |
| `idle` | U | exit: if invoked by the parent (not a self interrupt): schedule `PACKET_SERVICE_COMPLETION` (-1) at `now + bgutil_delay + packet_service_time` for the head of subqueue 1 |
| `busy` | U | enter: busy flag := 1. Exit on `PACKET_SERVICE_COMPLETION`: remove head of subqueue 1, `process_pkt` (11.3); if the subqueue is empty: busy flag := 0, else schedule the next completion. Exit on a self interrupt with code >= 0 (`OUT_PORT_SERV_COMP`, QoS only): go to `port_qos_dequeue` |
| `port_qos_dequeue` | F | dequeue from port `code`'s QoS queues, send to its MAC unless the port is disabled; schedule next dequeue at the port's MAC service end if packets remain |

Transitions: `idle` --`SERVICE_START` (non-self interrupt)--> `busy`; `idle` --`OUT_PORT_SERV_COMP`--> `port_qos_dequeue`; `busy` --`SERVICE_COMPLETE && QUEUE_EMPTY`--> `idle`; `busy` --`SERVICE_COMPLETE && !QUEUE_EMPTY`--> `busy`; `busy` --`OUT_PORT_SERV_COMP`--> `port_qos_dequeue`; `port_qos_dequeue` --`QUEUE_EMPTY`--> `idle`, else -> `busy`.

Model: a single FIFO server with deterministic service time `1/Packet Service Rate` (2 us by default) for all data frames of the node; BPDUs have their own server (section 12). A frame that arrives while the server is busy waits in subqueue 1.

### 11.2 Filtering database `[mre.c]` `[bsup.c]` `[bhdr.h]`

- Hash table of 109 buckets (`addr mod 109`), each a singly linked list with insertion at the head. Entry: station address, VLAN id, port number, `early_aging` flag, time stamp.
- `search(addr, vid, remove_if_aged)`: returns NIL for -1 and -4 addresses. Walks the bucket; a match requires the address and (SVL mode OR same VID). While walking, any non-matching entry that is aged is removed; a matching aged entry is removed and the search fails when `remove_if_aged`. "Aged" means `now - time_stamp > current aging time`, or (`early_aging` and `now - time_stamp > forward delay`).
- `learn(src, vid, port)`: skipped for `dest == -3` frames; existing entry: update port and time stamp, set `early_aging := (current aging time == forward delay)`; else insert a new entry with the same flag rule.
- Current aging time is `Aging Time` normally and `Forward Delay` while a topology change is in effect (sections 12.3, 12.5). `flush_aged(aging)` removes all entries older than `aging` and marks the rest for early aging. RSTP flushes the entries of a port (`flush_port`) and re-points entries from an old root port to a new one (`swap_port`).
- With Switch Sim Efficiency enabled the aging-time reduction on topology change is skipped; entries still age at `Aging Time` (300 s default).

### 11.3 Processing a data frame (`process_pkt`) `[mre.c]`

1. Detach the `bridge_indication`; if the input port is operationally down: destroy ("Port is operationally down").
2. VLAN-aware node (`Port-Based VLAN`): packet VID := tag VID if tagged, else the port PVID carried in the info record (an untagged frame entering counts in global VLAN statistics); apply the ingress rule: if the input port is not a member of that VLAN -> `Bridge.Traffic Filtered (packets)` += 1 and destroy ("Filtered by VLAN ingress rules"). Else fetch the VLAN's statistic handles and update `VLAN received` statistics (not for RSM arrivals). VLAN-unaware: VID := 0.
3. Port state of the arrival port (for the VLAN's tree under MSTP/PVST): `DISABLED`, `BLOCKING`, `LISTENING` -> count Filtered, destroy; `LEARNING` -> learn source then destroy; `FORWARDING` -> learn source, optional layer-4 redirection, then `forward`.
4. A broadcast destination destroyed on a non-forwarding, non-blocking port triggers a one-time log.

`forward(frame)`:
- Node with exactly one used port: destroy.
- Look up the destination (removing aged entries). Found: if the entry's port differs from the arrival port -> `send(frame, port)`; else destroy ("destined for the same LAN").
- Not found: flood to all used ports except the arrival port, iterating from the highest port number down to 1, sending copies and the original to the last one; an RSM (IP) port only receives the frame when the destination is the RSM MAC address or broadcast.

`send(frame, port)`:
- If the port's state (for the VLAN) is not `FORWARDING`: destroy ("Outgoing port in <state> state"); no statistic.
- VLAN-aware: egress rule: if the output port is not a member -> count Filtered, update VLAN dropped statistics, destroy. Else decide tagging: trunk ports send tagged; hybrid ports per the VLAN's `Tagging` setting; access ports untagged. Remove or add the tag accordingly (tag {VID, priority := user priority}); frames from the RSM carry the tag in the ICI `vlan_tag` field because `ip_dgram_v4` has no tag field.
- Write `Bridge.Traffic Forwarded (packets)` 1.0, `(bits)` size, `(packets/sec)` 1.0/0.0, `(bits/sec)` size/0.0 (not for frames that came from the RSM).
- `send_entity` (section 11.4) to the MAC, or `send_to_ip` for an RSM port. Afterwards clear `vlan_tag` in the request ICI.

### 11.4 Sending to a port MAC (`send_entity`, `entity_to_port_forward`, `entity_to_port_send`) `[mre.c]` `[bsup.c]`

- Same MAC type on both ports (Ethernet to Ethernet): the Ethernet frame is passed unchanged (the MAC reuses `fields`, rewrites `last_sent_mac_id` and pads). Different MAC types: the payload is decapsulated (tag moved into the ICI), segmented into 12000-bit pieces when going to Ethernet (`STBC_ETHERNET_MAX_DATA_SIZE 12000`; 35712 Token Ring, 18432 WLAN/TDMA), and the output MAC adds a new header.
- The `mac_request` ICI is filled with `dest_addr`, `src_addr`, `protocol_type` and installed; the frame is sent with `op_pk_send_forced` (immediate delivery) on the port's stream. Grouped (LACP) ports let the aggregation process choose the member stream.
- QoS disabled: direct send. QoS enabled: compute `total_size = size + ifs_size + (header? 208) + (tag? 32)`, enqueue in the port's priority queues (QM package), dequeue immediately if all queues are empty and the MAC is idle (`mac_service_end_time < now`), else keep it and schedule `OUT_PORT_SERV_COMP` with the port index as code at the MAC's service end time.

### 11.5 QoS outline (only when `QoS Support = Enabled`) `[mre.c]` `[bhdr.h]`

- Per-port service rate for the virtual output queue: Ethernet full duplex: link speed, `ifs_size 96`, `mac_header 208`, `tag 32`; Ethernet half duplex: link speed x 0.6 (`STBC_WIRED_HALF_DUPLEX_MAC_EFFICIENCY`), `ifs_size 0`; FDDI 100 Mbps (header 160, tag 80); Token Ring (header 168, tag 80); WLAN speed x 0.5 (header 224, tag 16); TDMA (header 64, tag 16).
- Up to 8 user priorities mapped to queues; schemes Strict Priority / WRR / MWRR / (M)WRR with one low-latency queue in a two-pool hierarchy. Statistics `Switch Output Port.Buffer Usage (bytes|packets)`, `Queuing Delay (sec)`, `Queue Delay Deviation (sec)`, `Traffic Dropped|Sent|Received (bits/sec|packets/sec)`, one set per queue `[mre.c]`.
- Out of scope for the first implementation; the hook is `entity_to_port_forward`.

### 11.6 Statistics `[mre.c]` `[disp.c]` `[bpe.c]` `[nd:switch]`

| Name | Writer | Capture |
|---|---|---|
| `Bridge.Traffic Filtered (packets)` | relay (dropped by state/VLAN rules) | bucket sum |
| `Bridge.Traffic Forwarded (packets)`, `(bits)`, `(packets/sec)`, `(bits/sec)` | relay | sum / sum_time |
| `Bridge.Traffic Received (bits/sec)`, `(packets/sec)` | dispatch | sum_time |
| `Bridge.Traffic Dropped (packets)` (local+global) | dispatch | sum |
| `Bridge.BPDU Traffic Received (bits/sec)`, `BPDU Traffic Sent (bits/sec)` (local+global) | BPE | sum_time |
| `RSM.Traffic Received/Sent (bits/sec|packets/sec)` | relay / dispatch | RSM only |
| `VLAN.Traffic Received (packets/sec)`, `VLAN.Traffic Received (bits/sec)`, `VLAN.Traffic Dropped (packets/sec)`, `VLAN.Traffic Dropped (bits/sec)`, `VLAN.Traffic Sent (packets/sec)`, `VLAN.Traffic Sent (bits/sec)`, `VLAN.Broadcast Traffic Dropped (packets/sec)` | relay; local and global; dimensioned by the annotation `VLAN <id>`; registered lazily the first time a VLAN sees traffic (VLAN-aware nodes only) | sum_time |
| `Switch Output Port.Buffer Usage (bytes)`, `(packets)`, `Queuing Delay (sec)`, `Queue Delay Deviation (sec)`, `Traffic Dropped (bits/sec)`, `(packets/sec)`, `Traffic Sent (bits/sec)`, `(packets/sec)`, `Traffic Received (bits/sec)`, `(packets/sec)` | relay; QoS enabled only; one set per output queue, annotated with the queue name | |

---

## 12. Bridge / switch: `bridge_protocol_entity` (STP / RSTP) `[bpe.c]` `[bhdr.h]`

### 12.1 Constants

| Name | Value |
|---|---|
| port states | `DISABLED 0`, `LISTENING 1`, `LEARNING 2`, `FORWARDING 3`, `BLOCKING 4` |
| `BPDU_SERVICE_COMPLETION` | self interrupt code 0 |
| timer codes | `HELLO 1`, `TCN 2`, `TOPOLOGY_CHANGE 3`; forward-delay timer of port p = `3 + p`; message-age timer = `3 + N + p`; hold timer = `3 + 2N + p`; RSTP root-forward and designated-forward timers follow (N = used ports) |
| `STBC_MAX_MSG_AGE_INC_OVEREST` | 1.0 s |
| `STBC_RSTP_PORT_MIGRATE_TIME` | 3.0 s |
| `STBC_TX_HOLD_COUNT` | 3 (RSTP TxHoldCount) |
| hold time (STP) | 1.0 s |
| `DOUBLE_PRECISION_RECOVERY` | 1e-12 |
| BPDU sizes | config 280 bits, RST 288, TCN 32 (section 3) |
| RSTP flags | TC 0x01, Proposal 0x02, role bits 0x0C (root 0x08, designated 0x0C, alternate/backup 0x04), Learning 0x10, Forwarding 0x20, Agreement 0x40, TCA 0x80 |

### 12.2 States

| State | Kind | Action |
|---|---|---|
| `init` | U | copy shared pointers; `bridge_id`; allocate per-port info, config BPDU templates and the three per-port timers; copy bridge timers; register the four BPDU statistics; performance checks unless sim efficiency: `2*(ForwardDelay - 1) >= MaxAge` and `MaxAge >= 2*(Hello + 1)` else fatal (scheduled sim end); `designated_root := bridge_id`, `root_port := 0`, timers := bridge values, TC flags false; `topology_change_time := ForwardDelay + MaxAge` (sim efficiency: `ForwardDelay`); `bpdu_service_time := 1/BPDU Service Rate`; per port: `port_id := (priority << 8) + port_no`, `path_cost`, `initialize_port` (become designated, state `BLOCKING` unless administratively down, timers inactive); `initial_port_state_selection` (12.4); RSTP initial roles; start hello timer; schedule `INIT_TIMER` self interrupt at now. Exit: generate the first configuration BPDUs on all designated non-disabled ports |
| `idle` | U | enter: busy flag := 0. Exit: FAIL or REMOTE interrupt -> `make_disabled(port)`; RECOVER or PROCESS interrupt -> `message_age_timer_expiry(port)` (re-enables); indirect invocation (BPDU arrival; endsim writes the spanning tree info file) -> schedule `BPDU_SERVICE_COMPLETION` at `now + bpdu_service_time`; direct invocation (self interrupt timer) -> `return_to_idle` |
| `busy` | U | enter: busy flag := 1. Exit: on service completion remove head of subqueue 0 and `process_bpdu`; if the subqueue is empty busy := 0 else schedule the next completion. FAIL/REMOTE/RECOVER/PROCESS handled as in idle; any other -> `return_to_busy` |
| `Timer_pr` | F | decode the interrupt code into one of HELLO, TCN, TOPOLOGY_CHANGE, FORWARD_DELAY(p), MESSAGE_AGE(p), HOLD(p), ROOT_FORWARD(p), DESIGNATED_FORWARD(p) and run the matching expiry handler; return to the state we came from |

Transitions: `idle` --`BPDU_SERVICE_START` (indirect invocation and not fail/recover/endsim)--> `busy`; `idle` --timer (direct)--> `Timer_pr` -> `idle`; `idle` --fail/recover/endsim--> `idle`; `busy` --queue empty--> `idle`; `busy` --queue not empty--> `busy`; `busy` --timer--> `Timer_pr` -> `busy`; `busy` --fail/recover/endsim--> `busy`.

### 12.3 STP (802.1D) procedures as implemented

Per-port record: `port_id`, `path_cost`, `designated_root`, `designated_cost`, `designated_bridge`, `designated_port`, `topology_change_acknowledge`, `config_pending`. Bridge record: `bridge_id`, `designated_root`, `root_port`, `root_path_cost`, current `max_age/hello_time/forward_delay`, bridge's own values, `topology_change_detected`, `topology_change`, `topology_change_time`, `hold_time`.

- `become_designated(p)`: port vector := {bridge designated root, bridge root path cost, bridge id, own port id}.
- `root_selection`: among ports that are not designated, not disabled and whose designated root < our bridge id, choose the best by (root id, designated cost + path cost, designated bridge, designated port, own port id), all ascending. If none: we are root (`designated_root := bridge_id`, cost 0); else `root_path_cost := designated_cost + path_cost` of the root port.
- `designated_port(p)` (the *predicate*, used wherever the algorithm asks "is this port designated?"): `p.designated_bridge == bridge_id && p.designated_port == p.port_id` - **both** halves. A port that received a BPDU from another port of the same bridge (two ports on one shared LAN, two parallel links between the same pair of switches) stores our own bridge identifier together with the *sibling's* port identifier and is therefore not designated: the equal-cost tie-break `port_id <= designated_port` leaves only the lower-numbered port designated and the other one blocks (RSTP role `Backup`). Dropping the second half makes both ports designated and forwarding, i.e. a permanent loop. **[corrected 2026-12-09: the first draft described only the selection condition below, which is a different predicate.]**
- `designated_port_selection`: a port becomes designated if it already is (the predicate above), or its stored root differs from ours, or our root path cost is lower than its designated cost, or equal cost and (our bridge id lower, or equal bridge and our port id <= its designated port id). With RSTP, a port whose priority vector actually changes also clears `synced`/`proposing`/`proposed`/`agreed` and, unless it is disabled, sets `new_info`.
- `supersedes(p, msg)`: msg root < stored root; or equal root and (msg cost < stored, or equal cost and (msg bridge < stored bridge, or equal bridge and (msg bridge != our id, or msg port <= stored port))).
- `port_state_selection`: root port -> clear pending/TCA flags, `make_forwarding`; designated ports -> stop message age timer, `make_forwarding`; others -> clear flags, `make_blocking`.
- `make_forwarding(p)`: only from `BLOCKING`: state := `LISTENING`, start forward-delay timer. `forward_delay_expiry(p)`: `LISTENING` -> `LEARNING` and restart the timer; `LEARNING` -> `FORWARDING` and, if we are designated for some port, `topology_change_detection`.
- `make_blocking(p)`: from any state other than DISABLED/BLOCKING: if it was FORWARDING or LEARNING (STP only) -> `topology_change_detection`; state := `BLOCKING`; stop forward-delay timer if it was LISTENING/LEARNING.
- `make_disabled(p)` (link failure): state := `DISABLED` (topology change if it was FORWARDING/LEARNING, STP only); RSTP bookkeeping (reset recent-root and TC timers, re-evaluate operEdge, flush the port's DB entries if it was designated); stop forward-delay timer; then run `message_age_timer_expiry(p)` to recompute roles.
- `topology_change_detection`: root bridge: `topology_change := true`, aging time := forward delay (+ active flush, unless sim efficiency), start topology-change timer (`topology_change_time`). Non-root (STP): if not already detected, `transmit_tcn` on the root port and start the TCN timer (period = hello time). Set `topology_change_detected`.
- `topology_change_acknowledged` (TCA seen on root port): clear detected flag, restore aging time, stop TCN timer. `acknowledge_topology_change(p)`: set TCA on the port and transmit a config BPDU. `topology_change_timer_expiry`: clear both TC flags, restore aging time.
- `transmit_config(p)`: if the hold timer is active (STP) -> `config_pending := true` and return later; RSTP: if a tx-count decrement interrupt is pending -> pending; else update tx_count lazily (`tx_count -= floor(now) - floor(last update)`, clamp 0) and if `tx_count >= 3` -> pending + schedule hold at the next integer second. Fill the template: the *bridge's* designated root, then the **port's** designated cost, designated bridge and designated port (on a designated port these equal the bridge's own vector, because designated-port selection copied them; on a *root* port they are the upstream bridge's values, which is what an 802.1w agreement echoes back); `message_age := 0` if root, else `floor((now - message_age_timer[root port].value + 1.0) + 0.5)` i.e. the age of the information on the root port plus a 1 s overestimate, rounded to whole seconds; copy current max age/hello/forward delay; flags TCA (port) and TC (bridge; RSTP: port's TC timer running). If `message_age >= max_age` do not send. Send an RST BPDU if the port protocol is RSTP; a node running RSTP with an STP port sends a config BPDU on designated ports and a TCN otherwise; an STP node sends a config BPDU and starts the 1.0 s hold timer. `hold_timer_expiry`: if `config_pending` -> `transmit_config`.
- `record_configuration_information(p, msg)`: copy the message vector; restart the message age timer: `value := now - message_age`, expiry at `now + max_age - message_age` (RSTP: `min(that, 3*hello)`).
- `record_config_timeout_values(msg)` (root port only): adopt max age, hello, forward delay; if the root turned TC on (and sim efficiency off): aging := forward delay with an active flush; if it turned TC off: aging := default; copy the TC flag.
- `process_bpdu`: ignore if the input port is operationally down. Write `BPDU Traffic Received` (local+global). Read `protocol_version_id` (>= 2 means RSTP-class). RSTP node: if the BPDU's protocol differs from the port's and more than 3 s passed since the last migration -> migrate the port protocol. TCN -> `process_tcn_bpdu` (designated port and not disabled: `topology_change_detection` + acknowledge); config/RST -> copy fields (MST BPDUs: `ext_root_path_cost`, `regional_root_id`) -> `process_config_bpdu`.
- `process_config_bpdu(p, msg)` (STP): port not disabled; if `supersedes`: record, `configuration_update` (root + designated selection), `port_state_selection`; if we stopped being root: stop hello timer and, if a topology change was detected, stop the TC timer, send a TCN and start the TCN timer; if `p` is the root port: `record_config_timeout_values`, `config_bpdu_generation` (send on all designated non-disabled ports), and if TCA was set -> `topology_change_acknowledged`. Else if `p` is designated: reply with a config BPDU on `p`.
- `message_age_timer_expiry(p)`: port becomes designated, `configuration_update`, `port_state_selection` (RSTP: role/state machine instead); if we became root: adopt our own timers; STP: `topology_change_detection`, stop TCN timer, `config_bpdu_generation`, start hello timer.
- `hello_timer_expiry`: STP: `config_bpdu_generation`; RSTP: send BPDUs on ports with new info / designated ports / root port with TC running, and if root and TC: `root_bridge_tc_status_update`. Restart hello timer (hello time). `tcn_timer_expiry`: `transmit_tcn`, restart (hello time).
- Timer bank: every scheduled timer event is remembered by code so that `stop_*` can cancel it; a fired timer removes itself.

### 12.4 Initial port state selection `[bpe.c]`

Same as `port_state_selection` except: designated ports initialise (not stop) the message age timer, and with RSTP an operEdge designated port goes straight to `FORWARDING`; others go `BLOCKING -> LISTENING` with the forward-delay timer. With the default sim-efficiency timers (forward delay 2 s) a freshly started switch forwards after 4 s; with real timers after 30 s (listening 15 + learning 15), which the bridge node model documents as "about 30 seconds to stabilize" `[nd:bridge]`.

### 12.5 RSTP (802.1w) additions `[bpe.c]` `[bhdr.h]`

Per-port RSTP record: role (`Disabled, Alternate, Backup, Designated, Root, Master`), `oper_ptp_mac`, `oper_edge`, `synced`, `proposing`, `proposed`, `sync`, `agreed`, `new_info`, `tx_count` + update time, `protocol_migration_time`, `recent_root_time`, `recent_backup_time`, `root_forward_expiry_time`, `tc_time`, `admin_edge`.

- Initial roles: all designated, `synced := true`, `proposing := true` on point-to-point non-edge ports.
- `received_bpdu_process(p, msg, type, flags)` records the message only in these cases, and does nothing at all for an inferior one (recording an inferior message would replace the port's stored vector with a worse one - and a message carrying our own bridge identifier back would make the port look like our own designated port, so root selection would ignore it): the message is **strictly** superior (`strict_superiority_check`: no "equal" case, unlike the 802.1D `supersedes`), or it comes from the same designated bridge and port with changed timers, or it is an exact repetition of the port's stored vector. Receiving any BPDU on an operEdge port clears operEdge (sets `sync`, clears `synced`; logs if Fast Start was explicitly Enabled). Root/designated ports process TC flags (`tc_flags_process`: TCN or TC bit -> set TCA on designated ports, start `tc_time` on all other non-edge root/designated ports (`tc_while` = 2 x hello on RSTP point-to-point ports, else forward delay + max age) and flush their DB entries; TCA bit stops the port's TC timer). Then: superior designated message (strict superiority, or same designated bridge/port with changed timers) -> record, clear synced/proposing/agreed, set `proposed` if Proposal bit and ptp, `configuration_update`, `port_state_and_role_selection`, adopt timers if root port; repeated designated message with equal vector -> set `proposed` if proposing bit (then run role selection skipping role computation), record; root-role message with Agreement bit on a ptp designated port with the same root -> `proposing := false`, `agreed := true`, run state selection; inferior/TCN -> nothing. Finally send BPDUs on ports with `new_info`, and if root or received on the root port update the bridge TC flag / aging time (TC on -> aging := forward delay; TC off -> default).
- `port_state_and_role_selection(skip_roles)`: first stamp the timers of the roles the ports hold *now* (the current root port's `recent_root_time := now`, a current backup port's `recent_backup_time := now`), then recompute roles (disabled - which also forces the port state to `DISABLED` -, root, designated via the `designated_port` predicate, else alternate/backup: backup when the designated bridge of the port is ourselves). A port that becomes designated stops its message age timer and runs `make_forwarding`, i.e. a designated port that gets no agreement walks the ordinary `BLOCKING -> LISTENING -> LEARNING -> FORWARDING` ladder with the forward-delay timer (two forward delays in all). Blocked ports flush their DB entries (except the old root port), set their recent-root timer to "expired" (`now - forward_delay`) and are `synced`. A new root port becomes forwarding immediately if it was not a backup port within the last 2 x hello and no other port was a recent root within the last forward delay (`recent_root_time + forward_delay <= now`); the check runs twice, once before the designated-port loop and once after it (the designated ports may have reset their recent-root timers in between), and if it still fails the root port walks the ordinary ladder (`make_forwarding`) with a root-forward timer scheduled for the earliest possible rapid transition. Both the root-forward and the designated-forward timer verify the conditions again when they expire, promote only a port that is still Root resp. Designated and (for the designated one) still LISTENING or LEARNING, and otherwise re-arm themselves; neither ever skips the ladder's LEARNING step on its own. Designated ports that are forwarding/learning fall back to LISTENING when `sync && !synced` or when a recent-root port exists while the new root port is not forwarding; a designated port becomes `synced` when (synced and sync) or (not synced and (listening or agreed or edge)); a non-forwarding designated port that is `agreed` or edge and not `sync` moves to FORWARDING at once (if recent-root timer expired or we are root or the root port forwards), else a designated-forward timer is set for `recent_root_time + forward_delay`; a non-forwarding ptp non-edge designated port that is neither proposing nor agreed sets `proposing` and `new_info`. If the root port is `proposed`/not synced and all other ports are synced: clear proposed/sync, set synced and new_info (this produces the Agreement reply).
- Making the root port forwarding re-points filtering entries from the old root port to the new one (`swap_port`) and starts the topology-change procedure (`tc_time` on all non-edge root/designated ports, flush their entries, `new_info`).
- RST BPDU flags: Agreement := synced, Proposal := proposing, TC := tc timer running, role bits designated or root, Learning/Forwarding from the port state.
- Message age timer with RSTP: `min(max_age - message_age, 3 x hello)`.

### 12.6 MSTP / PVST / LACP (outline only) `[mst.c]` `[pvst.c]` `[lacp.c]` `[disp.c]`

- `mst_bpe` replaces the BPE when VLAN scheme is port-based, creation mode `Multiple` and RSTP. It keeps per-tree port data (`MstpT_Port_Data_Per_Tree`) and uses `mst_bpdu`. Statistics: the same two `Bridge.BPDU Traffic ...`.
- `pvst_bpe` instances (one per VLAN with ports) run 802.1D per VLAN using BPDUs addressed to -4 that are tunnelled through the relay as data by non-PVST nodes.
- `lacp_l2` aggregates Ethernet ports (states `INIT, WAIT, TX_LACPDU, RX_LACPDU, PORT_SELECTION, PORT_FAILREC`), publishes the group MAC into member MACs' `my_group_address`, and is consulted on every send to a grouped port.
These three are not required for the wave-3 Ethernet module; the design must leave the dispatch hooks (BPDU classification by destination -4/-3, grouped-port send) in place.

---

## 13. ARP: `ip_arp_v4` `[arp.c]` `[arp.m]` `[arp.h]`

### 13.1 Attributes (`ARP Parameters` compound, one row; only read when sim efficiency is off) `[arp.m]` `[arp.c]`

| Attribute | Type | Default | Symbol set | Meaning |
|---|---|---|---|---|
| `Cache Size` | integer | 10 | 5, 10, 25 | maximum entries |
| `Request Retry Limit` | integer | 4 | 2, 4, 6 | ARP requests per pending entry before giving up |
| `Response Wait Time` | s | 5.0 | 2.0, 5.0, 10.0 | age given to a pending entry (retransmit period) |
| `Age Timeout` | s | 600.0 (binary default decoded; the symbol list offers 300, 600, 1000) | 300, 600, 1000 | age given to a resolved entry on creation/use |
| `Timer Granularity` | s | 5.0 | 2.0, 5.0, 10.0 | period of the aging sweep |
| `Maximum Queue Size` | integer | 10 | 5, 10, 25 | packets held per pending entry |
| (simulation attribute) `ARP Sim Efficiency` | toggle | Enabled | | section 14 |

Constants: `ARPC_REQUEST 1`, `ARPC_REPLY 2`, `NET_PROT_IP 0x0800`, `NET_PROT_ARP 0x0806`, `NET_PROT_IPv6 0x86DD`, `ARPC_BROADCAST_ADDR -1`, `ARPC_UNDEF_SUBINTF_INDEX -2`; entry states `Free 10, Pending 11, Resolved 12, Permanent 13` (Permanent is never assigned by the model) `[arp.c]` `[arp.h]`.

### 13.2 States

| State | Kind | Action |
|---|---|---|
| `INIT` | U | register (`protocol="arp"`, `location="mac_if"`); create the `ip_mac_req` ICI; self interrupt. Exit: `arp_sim_eff := simulation attribute` (forced false when a SITL gateway exists); if off: create the cache list and read the six attributes |
| `wait`, `wait_0`, `wait_1` | U | three consecutive self interrupts at time 0 so that IP finishes building its interface table and MACs finish address assignment. Each of the three has the same **exit executive** as `INIT`, `arp_table` and `WAIT` (re-read `op_intrpt_type` / `op_intrpt_strm`), and leaves on the condition `SELF_NOTIF` only, so a stream or remote interrupt arriving during initialisation matches no transition and is reported ("no transition out of an unforced state"); it does not advance the state |
| `arp_table` | U | self interrupt; exit: `arp_init` (13.3) |
| `WAIT` | U | exit: `IP_ARRIVAL` (stream from IP) -> `packet_from_ip`; `DLL_ARRIVAL` (stream from MAC/mac_if) -> `packet_from_mac`; `TIMER_EXP` (self) -> `timer_expiry`; `NODE_FAILREC` (remote) -> invoke IPv6 ND child; `UNKNOWN_PACKET` (any other stream) -> destroy. Always back to `WAIT` |

Order: `INIT -> wait -> wait_0 -> wait_1 -> arp_table -> WAIT` (five time-0 self interrupts before ARP is operational). Every one of the six states is unforced. Module interrupt attributes: `begsim intrpt` **enabled**, `endsim intrpt` disabled, `intrpt interval` disabled, `priority` 0, failure/recovery `disabled` (decoded from the binary attribute table of `ip_arp_v4.pr.m`: the enabled toggle is the byte pattern `02 02 0a 00000001`, the disabled one `02 02 02 00000000`, cross-checked against `eth_sink_v2` (both off), `ethernet_mac_v2` (begsim only) and `bridge_dispatch_v2` (both on)). The first aging sweep is scheduled by `arp_init` at `now` only when sim efficiency is off and an interface was found; thereafter every `Timer Granularity` seconds.

### 13.3 `arp_init` `[arp.c]`

`INIT` publishes exactly two registry attributes for ARP itself, `protocol = "arp"` and `location = "mac_if"`, and nothing else (in particular no `module objid` of its own: no code path reads it).

Find the node's single IP process (fatal if 0 or >1) and the lower layer: a `protocol="mac"` neighbour (>1 fatal), else a neighbour publishing the registry attribute `mac_if = "TRUE"` and the MAC below *that* module, else a `bridge` process with `location="mac_if"` (RSM switch); none -> the node is unconnected and ARP stays idle. Read the MAC's `address` into `hardware_addr`, but **only past the "Not Used" gate below**: the assignment is the last statement of the block guarded by `ip addr index != -1`, so an unconnected node and an ARP whose stream from IP is unused both keep the state variable's initial value. It *is* assigned when no interface matches, because nothing between the gate and the assignment reads it.

The three lower-layer searches differ in both key and scope, which matters for a 1:1 port:
- the key of the second search is `mac_if = "TRUE"`, **not** `location = "mac_if"`. `ip_arp_v4` and `ethernet_mac_interface` both publish `location = "mac_if"`, so searching on that would match ARP itself; the only publishers of `mac_if = "TRUE"` are the generic multiplexer interface modules (`oms_mux_demux_mac_support.ex.c`, together with `protocol = "mac_interface"`).
- the IP search is node-scoped with no neighbour restriction, while all three lower-layer searches are restricted to *stream neighbours* of the ARP module (and the nested MAC search to neighbours of the interface module). A node where ARP is not directly adjacent to the MAC therefore only works through the `mac_if` path. Determine the IP interface this ARP serves by matching IP's outgoing stream index with the interface table (`port_num`), handling group (aggregate) interfaces by member stream; the stream attribute `ip addr index == -1` ("Not Used") disables this ARP. A **shut-down interface is not a candidate**: IP leaves it out of the table it publishes, so `local_intf_ptr` stays NIL and that ARP never becomes operational - it answers no request, resolves no next hop, runs no ageing sweep and registers none of its addresses. Build the VLAN <-> sub-interface tables. Streams to/from MAC or mac_if are discovered via the topology helper.

The lower-layer address and type land in the interface record in **both** modes, and only the rest is mode-dependent:
- the MAC address and the type `LAN` (= 1) are written into the physical interface record. With sim efficiency this happens inside the registration call, which is skipped altogether for a group (aggregate) interface - so a group interface in efficiency mode keeps `lower_layer_addr` unset and `lower_layer_type` invalid (0). With efficiency off it happens unconditionally.
- with sim efficiency, every address of the interface is additionally registered in the global lower-layer address table (NATO): the physical interface (index -1) and each sub-interface, primary range and every secondary range, **but only for a (sub-)interface on which IPv4 is active and which is not unnumbered**. Each address is registered twice: once with the MAC address and once with the sub-interface index under a second address type, which is how IP recovers the minor port of a resolved next hop.
- with efficiency off the first ageing sweep is scheduled at `now`.

The IPv6 neighbour-discovery child is created when the **physical** interface has IPv6 active - that one flag, not the OR over the sub-interfaces, because the interface table guarantees the physical flag is set whenever a sub-interface has IPv6. The new process handle is then stored in the physical interface record and in every sub-interface record that has an ND record, and the child is invoked once with an initialisation record (interface, the streams to IP and to the MAC, the MAC ICI, the sub-interface-to-VLAN table).

### 13.4 Cache structure and algorithms `[arp.c]`

Entry: {state, ip_addr, phys_addr, age (s, decremented by granularity), num_attempts, queue (list of {packet, subintf_index}), protocol_type, hardware_type}. The cache is an ordered list, searched linearly by IP address. A freshly created entry is {state Free, ip_addr 254.254.254.254 (`IPC_ADDR_INVALID`), phys_addr -2 (`IPC_PHYS_ADDR_INVALID`), age 0, attempts 0, empty queue}.

Age arithmetic (added by this pass, it changes results): `age` is an `int` holding whole seconds while `Age Timeout`, `Response Wait Time` and `Timer Granularity` are all doubles. Every assignment and every decrement therefore goes through a C truncation towards zero: `age := (int) Age Timeout`, and the sweep computes `age := (int)(age - Timer Granularity)`. With a granularity of 2.5 an age of 600 becomes 597, not 598 - subtracting a *truncated* granularity would be wrong. The replacement rule's initial threshold is `(int) Age Timeout` for the same reason. (A port must also guard the conversion: for an attribute like 1e100 the model's own cast is undefined behaviour.)

The entry-update procedure takes one sentinel per field, and two of those sentinels collide with legal values, which is observable (added by this pass):
- the "leave the IP address alone" sentinel is `IpI_Default_Addr` = 0.0.0.0, so an entry can never be *given* the address 0.0.0.0: a request for that next hop leaves the entry at 254.254.254.254 and no later lookup matches it, so every packet to 0.0.0.0 creates another entry.
- the "leave the physical address alone" sentinel is -2, which is exactly `IPC_PHYS_ADDR_INVALID`, the "no physical address" value. A learnt MAC address can therefore never be reset to unset.
- the `num_attempts` parameter does not assign, it **increments**: any value other than the ignore sentinel adds one. The callers pass a second sentinel (`ARPC_ATTEMPTS_UPDATE`) to say "add one", which is how a new entry reaches attempts = 1.

`packet_from_ip(pkt, ICI ip_arp_req_v4)`:
1. Read `next_addr` (fatal if missing). IPv6 next hop -> hand to the IPv6 ND child and stop.
2. Copy `src_mac_addr` (HSRP virtual MAC, -1 if none) into the MAC ICI; also `hsrp_info`.
3. `subintf_index := ICI.minor_port` if the interface has sub-interfaces, else physical.
4. Broadcast / multicast / interface-broadcast next hop -> send with destination -1. The interface-broadcast test runs over the primary range of the sub-interface the packet came down on **and every one of its secondary ranges** (the reference loop starts at index -1, the primary, and continues through the secondaries), so the directed broadcast of a secondary subnet is broadcast, not ARP-resolved.
5. Sim efficiency on: look up the MAC address of the next-hop IP in the global table; found -> send; not found -> record the time, the module and the address in the address-error log (plus a one-time simulation log) and destroy the packet. If the table reports the address as a duplicate (two interfaces registered it) a one-time log says so and the packet is sent to the registration that is kept.
6. Sim efficiency off: find the entry. Resolved/Permanent: refresh age to `Age Timeout` (not Permanent), send with the stored MAC. Pending: append the packet to the entry queue if its length < `Maximum Queue Size`, else destroy it. No entry: create one (13.5), state Pending, ip := next hop, age := `Response Wait Time`, attempts := 1, queue the packet; broadcast an ARP request.
7. Destroy the IP ICI when IP asked for it.

`send(is_arp, pkt, dest_mac, subintf, stream)`: ICI `dest_addr := dest_mac`; ARP packets: ICI `protocol_type := 0x0806`, packet `protocol type := 0x0800`, `hardware type := 1`; IP packets: ICI `protocol_type := 0x0800`; `vlan_id := VID of the sub-interface` or 0; install ICI; forced send on the stream; uninstall.

`request(target_ip, subintf)`: new `arp_v2` with src hw/protocol := our MAC / interface IP, dest hw := -1, dest protocol := target, opcode 1; `send` to -1.

`packet_from_mac(pkt)`:
1. `lac_pdu` -> straight to IP.
2. Sub-interface from the `vlan_id` of the arriving ICI (untagged = VLAN 1; a tagged VID with no sub-interface -> drop with log; untagged with no match -> let IP decide).
3. Sim efficiency on, or packet format not `arp_v2` -> `ip_packet_from_mac`: destroy if the interface is shut down; ICMPv6 on an IPv6-enabled interface -> ND child; IPv6 packet on an IPv6-disabled interface without an MPLS shim -> destroy; otherwise forward to IP, installing an `ip_arp_ind_v4` ICI with `minor_port` when a sub-interface index is known.
4. ARP packet: read opcode, sender hw/protocol, target hw/protocol. If an entry for the sender IP exists and is not Permanent: update its MAC and age := `Age Timeout` (state unchanged). If the target IP is one of ours (or an active HSRP virtual address): existing Pending entry -> state := Resolved and send all queued packets to the stored MAC; no entry -> create a Resolved entry {sender IP, sender MAC, age := Age Timeout}. Then: request -> reply by swapping addresses in the same packet (opcode 2, src hw := our MAC or the virtual MAC, src protocol := target IP, dest := sender) and unicast it to the sender MAC; reply -> destroy the packet. Target IP not ours -> destroy (RFC 826 would still merge the sender mapping only if an entry exists, which is what the update above does).

`timer_expiry` (every granularity): for each entry, in list order, with the list size captured before the loop and the index rewound on every removal: Permanent -> skip; Resolved -> `age -= granularity`, delete when `age <= 0` (its queue packets are destroyed too); Pending -> `age -= granularity`; when `age <= 0`: if `num_attempts < Request Retry Limit` re-broadcast the request (sub-interface of the packet at the **head** of the queue, read before the age update), `age := Response Wait Time`, `num_attempts++`; else delete the entry and destroy its queued packets (with a trace message naming the address that was given up). Reschedule the sweep at `now + Timer Granularity`.

Two notes added by this pass:
- the request is rebuilt from `queue[head].subintf_index` without checking that the queue has anything in it. The queue of a Pending entry is only empty when `Maximum Queue Size` is 0, in which case the model dereferences a null pointer. A port should fall back to the physical interface.
- the give-up trace message reads the deleted entry's IP address *after* the entry has been freed (a use-after-free on the trace path only).

### 13.5 Cache replacement `[arp.c]`

If the cache is full when a new entry is needed: delete the Resolved entry with the smallest age (ties: last one scanned; initial threshold = `(int) Age Timeout` with `<=` comparison), else the Pending entry with the most attempts (strict `>` from 0, so a pending entry with 0 attempts is never chosen; the model always sets attempts >= 1), else fatal. Deleting an entry destroys its queued packets. Both scans run over `Cache Size` indices rather than the list size, which is safe only because they are reached exactly when the list is full; a port that scans the list is equivalent.

### 13.6 Interactions summary

IP -> ARP: stream with `ip_arp_req_v4` ICI. ARP -> MAC (or mac_if): stream with `ip_mac_req` ICI, forced send. MAC -> ARP: stream with `eth_mac_ind` ICI (`vlan_id`, `protocol_type` used). ARP -> IP: **scheduled** stream send (not forced), optional `ip_arp_ind_v4`. No statistics are registered by ARP `[arp.c]`. Trace labels: `arp`, `arp_timer`.

### 13.7 Not in this model (verified, added by this pass) `[arp.c]`

`ip_arp_v4.pr.c` contains no proxy ARP, no gratuitous ARP and no duplicate-address detection: the strings `proxy`, `gratuitous` and `duplicate` do not occur anywhere in it, and no code path sends an unsolicited request or reply, answers for an address that is not the node's own, or compares an incoming sender address against its own to detect a conflict. A reply is only ever produced in answer to a request whose *target* protocol address is one of this interface's own addresses (or an active HSRP virtual address). Across the whole standard model library, proxy ARP appears only in the MANET route-discovery models (DSR, AODV) and in `hsrp_group`, never in the IPv4 ARP model. An implementation that aims at 1:1 parity must therefore **not** have them; adding them would change results in every scenario where a router sits between two subnets.

IPv6 Neighbour Discovery is likewise not part of this model. `ip_arp_v4` spawns a separate child process model `ipv6_nd` when at least one sub-interface has IPv6 enabled, and hands it (a) every next hop whose address family is IPv6, (b) every ICMPv6 datagram arriving from the lower layer on an IPv6-enabled interface, and (c) the node failure/recovery interrupt. ND itself - the solicitation and advertisement formats, the neighbour cache, DAD, router discovery - lives entirely in `ipv6_nd` and belongs to the IPv6 wave. The ARP module only has to keep those three hand-off points.

### 13.8 ICI shape note (adaptation, added by this pass)

`ip_arp_req_v4.next_addr` is a *pointer* to an `InetT_Address` structure in the real model, read with `op_ici_attr_get_ptr`. Our ICIs are typed value bags, so the next hop travels by value in three fields: `next_addr family` (4 or 6), `next_addr` (the 32-bit IPv4 address) and `next_addr v6` (16 bytes). Everything else about the ICI - names, defaults, who creates and who destroys it - is unchanged. `destroy_after_arping` is read and ignored, because an ICI that travels with an interrupt is a value here and needs no explicit destruction.

### 13.9 The two pointer hand-offs and their type tags (adaptation, added by the fixer pass)

ARP reaches two objects it does not own through integer-valued attributes, the way the reference registry carries pointer attributes:

| What | Key | Type tag that must match |
|---|---|---|
| IP's interface table (`IpInterfaceTable`) | registry attribute `module data` of the `protocol = "ip"` process | registry attribute `module data kind` = `netlab::arp::IpInterfaceTable/1` |
| the network-wide lower-layer address table (`AddressTable`) | sim attribute `ARP Lower Layer Address Table` | sim attribute `ARP Lower Layer Address Table Type` = `netlab::arp::AddressTable/1` |

Neither handle is ever cast without its tag, so a process that publishes a different record under `module data` (which the future `ip` module will do) is reported through `op_sim_end` rather than dereferenced, and a stray number under the sim attribute cannot become an `AddressTable`. The tags are our addition; the reference model has a single global table reached through a function and needs none.

Lifetime: the owner of `IpInterfaceTable` must keep it and its `Interface` records alive for the run, and must not erase, insert-before or reorder interfaces once the run has started - ARP stores the *index* of the interface it serves and resolves it on every use, so appending is safe but renumbering is not.

---

## 14. Simulation-wide attributes `[esup]` `[simattr.c]` `[bsup.c]` `[arp.m]` `[hub.m]`

| Attribute | Type | Default when absent | Effect |
|---|---|---|---|
| `Eth Hub Optimization` (GUI label `Ethernet Hub Sim Acceleration`) | toggle | Disabled | section 6 |
| `ARP Sim Efficiency` | toggle | Enabled | no ARP traffic; global IP->MAC table; an unresolvable next hop is logged and the datagram dropped |
| `Switch Sim Efficiency` | integer/toggle | Enabled (1) | STP timers 1e100/1e100/2.0 s, no re-convergence, no aging reduction, topology-change log on failures |
| `FDDI Hop Propagation Delay` | double | 3.3e-6 | QoS only |

Because all three default to the efficient setting, a 1:1 default scenario has: no ARP frames, a single initial round of BPDUs per bridge, ports forwarding at t = 4 s, 300 s filtering-database aging, real hubs broadcasting to all ports.

---

## 15. Known simplifications and deviations from the standards

Ethernet / MAC `[mac.c]` `[hub.m]`:
1. Addresses are 32-bit integers (auto-assigned small numbers), not EUI-48; broadcast is -1. No FCS checking (`fcs` field is size-only); no bit errors by default.
2. A hub is modelled centrally: it toggles state variables inside the attached MACs and sends remote interrupts; stations attached to a hub do not sense carrier themselves. Collision detection on a hub is "second receiver becomes busy", reported after one link delay. Directly connected half-duplex MACs detect collision when their own receiver goes busy during transmission.
3. The collided frame is aborted 32 bit-times after the collision is detected at the MAC (jam), via a transmitter channel `abort` command; the first 32 bits plus whatever was sent remain on the wire.
4. Backoff slots are `floor(U(0, 2^min(n,10)))`, which matches 802.3 numerically, but the "late collision" check uses `frag_time > slot_time` with `slot_time = 512 (or 4096) bit times` and the frame is discarded without retry, as 802.3.
5. Minimum frame = 576 bits including preamble; maximum payload 12000 bits (1500 bytes); jumbo frames are dropped, not fragmented (except SAR segments created by multi-protocol switches).
6. Full duplex is a pure FIFO with `size/rate + 96/rate` service; no PAUSE frames (802.3x) and no flow control.
7. Carrier extension pads to 4096 bits only when bursting is off; a burst sends subsequent frames with one IFG spacing and holds the medium for 65536 bit times; the burst timer is checked at frame end (`burst_end > now + IFG`).
8. 10 Gbps forces full duplex; mismatched duplex settings on a direct link are resolved to full duplex (not to half duplex as auto-negotiation would).
9. End-to-end delay statistic measures from encapsulation at the sender MAC to decapsulation at the receiving station MAC (includes MAC queueing, deference, backoff, transmission, propagation).
10. VLAN tag presence adds 32 bits only when a VID != 0 is given; priority-only tags (VID 0) are never created by the MAC.

Bridging `[disp.c]` `[mre.c]` `[bpe.c]`:
11. One central relay server per node (service time 1/Packet Service Rate) instead of per-port forwarding engines; no input buffering limits other than the subqueue capacity.
12. STP costs follow the 802.1D-1998 table (10 Mbps 100, 100 Mbps 19, 1 Gbps 4) extended by a power-of-5 formula; 802.1t (20000-based) costs are not used.
13. Message age is computed as `floor(elapsed + 1.0 + 0.5)` seconds (whole-second ages with a 1 s overestimate), and BPDUs whose age reaches max age are not sent.
14. Hold timer is a fixed 1.0 s between config BPDUs per port (STP); RSTP uses TxHoldCount 3 per second with lazy decrement at integer-second boundaries.
15. Topology change with sim efficiency: timers never expire, aging is never reduced, failures only write a log; the bridged network does not reconverge.
16. Filtering database: 109-bucket hash with lazy aging during lookups plus active flushes on topology changes; aging decisions use strict `>` on elapsed time.
17. BPDUs are OPNET-internal packets inside `ethernet_v2` with type 1 and destination -2 (no LLC/SNAP header); the MAC decapsulates them even on bridge ports.
18. Unknown-unicast flooding iterates ports from highest to lowest number; copies are created for all but the last port. Our implementation must reproduce the resulting event order (highest port first).

ARP `[arp.c]`:
19. Default mode has no ARP traffic at all; with efficiency off there is no gratuitous ARP, no proxy ARP, no duplicate-address detection and no permanent entries (see 13.7, verified against the sources), replies are produced by rewriting the request packet (so the reply carries the request's packet id), pending entries are retried on the sweep boundaries up to `Request Retry Limit` times (4) then the queued packets are destroyed, resolved entries live `Age Timeout` seconds since last use (refreshed by every send and by every ARP frame from that IP), cache replacement evicts the resolved entry nearest to expiry.
20. ARP learns from any ARP frame whose sender IP already has an entry, but creates new entries only for frames targeted at itself (RFC 826 merge rule).
21. Entry ages are whole seconds held in an `int` while the timer attributes are doubles, so a fractional `Timer Granularity`, `Response Wait Time` or `Age Timeout` truncates on every assignment and every decrement (section 13.4).
22. ARP registers no statistics at all. Everything observable about it is the traffic it produces, the cache, and the two trace labels. Any "ARP statistics" in a results comparison must come from the MAC below it.
23. **Diagnostic wording is ours, not the reference's (clean-room).** Which conditions end the simulation and which only warn is 1:1 with the reference, but every message text is written from scratch: `op_sim_end` is called with the prefix `netlab arp (ip_arp_v4) error:` and `op_sim_message` with `netlab arp (ip_arp_v4) warning:`, and the bodies name the condition in our own words ("this node does not hold exactly one ip process", "more than one mac process is adjacent to this arp process", "the cache is full and holds no entry that may be replaced", "no reply for <addr>: giving up on that next hop", ...). A test that asserts on a message must use our wording. No message string of the reference model appears in this repository.
24. **Attribute validation added by this port.** A `Timer Granularity` of 0 (or negative, or not finite) makes the reference model reschedule its ageing sweep at the current simulation instant for ever: the run makes no progress and prints nothing. Because a hang is not an observable simulation result, our model refuses the configuration - `op_sim_end` with "ARP Parameters: Timer Granularity must be a finite value greater than zero", and no sweep is started. The same check rejects a non-positive `Response Wait Time`, a negative or non-finite `Age Timeout` and a negative `Cache Size`, `Maximum Queue Size` or `Request Retry Limit`. Every value the GUI can produce passes.
25. **The efficiency mode requires a zero end lookahead (determinism).** The global lower-layer address table is the only ARP state shared between nodes, and it is written during each ARP's time-0 initialisation while it is read on the datagram path. Nothing orders those two in simulation time, so with `NetworkConfig::end_lookahead > 0` (partitions may run ahead of each other) a partition can reach its first datagram before another partition has registered its addresses, and the number of frames on the medium would depend on the thread count. Our `arp_init` therefore ends the simulation when the efficiency mode meets a non-zero lookahead. The cache mode keeps no shared state and is bit-identical for any lookahead (tested). Removing the restriction needs a kernel-level "all partitions have finished time 0" barrier.
26. **The two pointer hand-offs are type-tagged.** The interface table travels from IP to ARP as an opaque integer in the registry attribute `module data`, and the address table from the network to ARP in the sim attribute `ARP Lower Layer Address Table`, because that is how the reference registry carries pointer attributes. Our adaptation: each handle is accompanied by a type tag (`module data kind`, `ARP Lower Layer Address Table Type`) that must read `netlab::arp::IpInterfaceTable/1` / `netlab::arp::AddressTable/1` before the integer is cast. A publisher of something else under the same key - e.g. the future `ip` module with its own module-data record - is diagnosed ("the ip process of this node publishes a module data record this model does not know") instead of being dereferenced. ARP also keeps the *index* of its interface in `IpInterfaceTable::interfaces`, never the address of a vector element, so IP may append to the table while the simulation runs.

---

## 16. Acceptance tests (analytic where possible)

Notation: `R` = bit rate, `L` = frame size in bits including preamble (payload + 208, + 32 if tagged, min 576), `IFG = 96/R`, `d` = propagation delay. Each test is deterministic unless stated.

Ethernet MAC, full duplex (default mode)
1. Frame sizes: payload 46 bytes (368 bits) -> frame 576 bits; payload 1500 bytes -> 12208 bits; payload 1500 bytes with VID 10 -> 12240 bits; payload 1501 bytes -> dropped at the MAC (Load counted, Traffic Received not), one log. Payload 1 byte -> 576 bits.
2. Single frame station A -> station B over 100BaseT with `delay = 10 us`: B's `Ethernet.Delay` = `12208/1e8 + 10e-6 = 132.08 us`; with 10BaseT 1230.8 us. `Traffic Received (bits)` at B = 12000 (payload size), Load (bits) at A = 12000.
3. Back-to-back frames: N frames offered at t = 0 to an idle FDX MAC: frame k leaves at `t_k = (k-1) * (L/R + IFG)`; the receiving MAC delivers frame k at `t_k + L/R + d`. Verify `next_transmission` bookkeeping and that no frame starts before `now >= next_transmission - 1e-12`.
4. FDX MACs never raise collision count and never read statistic wires (edge triggers disabled).
5. Mixed configuration: A half duplex, B full duplex on a direct link -> both report full duplex after init (attribute rewritten), mismatch log once per MAC.
6. 10 Gbps link with half duplex configured -> forced full duplex + log; 10 Gbps MAC attached to a hub -> simulation ends with an error.

Ethernet MAC, half duplex direct link (no hub)
7. Deference: after a reception ends at `t_e`, a frame queued at `t_q` with `t_e <= t_q < t_e + IFG` starts at exactly `t_e + IFG` (one `Intframe_Gap_Off` event; the duplicate-scheduling guard must not create a second event).
8. Collision test: two MACs start transmitting at `t = 0` and `t = d/2` (d < 512/R). Each detects the collision when its receiver goes busy (`d` resp. `d/2` after the other's start), jams 32 bit-times, aborts, records `frag_time`, then backs off `floor(U(0,2)) * 512/R`. `Collision Count` = 1 on each MAC. The sequence of `max_backoff` after n collisions of the same frame is 2, 4, 8, ..., 1024 (n = 1..10) and stays 1024 for n = 11..15; the 16th failed attempt destroys the frame and logs "attempt limit exceeded"; `Transmission Attempts` is written only for successful frames with the attempt count (1 for a clean send).
9. Late collision: collision detected `> 512/R` after frame start (use a link with `d > 512/R`, which also triggers the propagation-delay warning) -> frame dropped without backoff (`tx_comp_status` late), `Collision Count` still incremented.
10. Analytic throughput check (statistical, 20 seeds): two saturated half-duplex stations on a direct 10BaseT link with 1500-byte frames; compare mean throughput and collision rate between our simulator and OPNET (aggregate only, per the validation plan). Expect utilisation well above 0.9 because both stations defer correctly after each frame.

Hub
11. Hub init: all client MACs end with `connected_to_hub = true`, half duplex (a full-duplex station on a hub is downgraded with a trace note); mixed link rates on one hub -> fatal; hub-to-hub link -> fatal; a hub with 1000BaseX links uses slot 4096 bit-times and IFS 9.6e-8.
12. Deference timing: station S1 starts transmitting at t0 on a hub with link delays `d_i`; station S2's `time_def_chng` becomes `t0 + d_1 + d_2` ... precisely: the hub sees `RX_BUSY_HIGH` at `t0 + d_1` and sets every client's `hub_busy := 1`, `time_def_chng := t0 + d_1 + d_i`. After the frame ends (hub receiver idle at `t0 + d_1 + L/R`), each client gets `hub_busy := 0`, `time_def_chng := t0 + d_1 + L/R + d_i + IFS` and a `Deference_Off` remote interrupt at that time. A frame queued at S2 during deference starts exactly at that time.
13. Hub forwarding: a unicast frame from S1 to S2 on a 4-port hub with optimization disabled is copied to the three other ports (S2, S3, S4); S3 and S4 destroy it (not their address, `last_sent_mac_id` != theirs, not promiscuous). With optimization enabled only S2 receives a copy; if S2's address is unknown to the hub (e.g. a bridge behind it), only Bridge-type clients receive copies. `Traffic Forwarded (bits/sec)` counts L once per received frame, not per copy.
14. Hub collision: S1 and S2 start within `d_1 + d_2` of each other; hub enters `collsn`, writes `Collision Count` += 2, sends `Collision_On` to both after their link delays (all clients if optimization disabled); both MACs jam/abort/backoff; frames that still complete at the hub during `hold` are destroyed and counted as received. The sum of station `Collision Count` equals the hub's count.
15. Statistics: hub `Utilization` is 1.0 while any receiver is busy and 0.0 otherwise (time-average capture).

Gigabit half duplex / bursting
16. 1000BaseX, two half-duplex stations, Frame Bursting Enabled: a 576-bit frame is transmitted as 4096 bits (carrier extension) when sent alone; when a second frame is queued at `FRM_END` and `now + IFG < burst_start + 65.536 us`, the MAC enters burst mode: `Burst ON/OFF` writes 1, the next frame is sent after exactly one IFG without carrier extension and without deference; the burst ends when the queue is empty or the remaining burst time < IFG; `Burst Duration` and `Burst Size` are written once per burst. With `Frame Bursting Disabled` every short frame is extended to 4096 bits and contends normally.

Bridge / switch (default: RSTP, Switch Sim Efficiency Enabled)
17. Initialisation: two switches connected by one link; both start as root with all ports designated and BLOCKING -> LISTENING; forward delay is 2.0 s so all ports reach FORWARDING at t = 4.0 s (listening 2 s, learning 2 s); the RSTP proposal/agreement exchange on the point-to-point link may make the designated port forward earlier once the agreement arrives (verify against OPNET event trace); exactly one initial config/RST BPDU per designated port (288-bit RST BPDU inside a 576-bit frame, type 1, dst -2, src = bridge id); no hello refresh (hello = 1e100). Frames received before a port is FORWARDING are counted in `Bridge.Traffic Filtered (packets)` and destroyed (LISTENING/LEARNING: destroyed; LEARNING also learns).
18. Root election: switches with priorities 32768 and 4096 -> the 4096 one is root; equal priorities -> lower bridge address wins; auto-assigned bridge addresses equal `first connected port MAC + 0x0000FFFF00000000`, so a switch with any configured port `MAC Address` always beats auto-addressed ones.
19. Loop: three switches in a triangle, 100BaseT links (cost 19 each): the two non-root bridges pick the direct link to the root as root port (cost 19 vs 38); on the third link the bridge with the lower bridge id is designated, the other port is `BLOCKING` (role Alternate). Broadcast frames are flooded without duplication once converged.
20. Learning and forwarding: host A on port 1, host B on port 2 of a 4-port switch. First frame A -> B (B unknown): flooded to ports 4, 3, 2 in that order (highest first; copies for 4 and 3, original to 2), `Traffic Forwarded (packets)` += 3. Reply B -> A: forwarded only to port 1 (A learned). Each forwarded frame suffers exactly `1 / Packet Service Rate = 2 us` relay delay (plus waiting if the server is busy); the frame's `fields.src/dst` are preserved and `last_sent_mac_id` is rewritten by the output MAC; the MAC on the output port pads/encapsulates nothing (frame already `ethernet_v2`). Frames destined to the port they came from are destroyed.
21. Aging: with `Aging Time = 300`, an entry not refreshed for > 300 s is treated as unknown on the next lookup (flooding resumes). Set `Aging Time = 10` in a test, send A -> B at t = 0 and B -> A at t = 11: the second frame is flooded.
22. Dispatch statistics: every accepted frame writes `Bridge.Traffic Received (bits/sec)` = frame size and `(packets/sec)` = 1 followed by 0.0; `Traffic Dropped (packets)` counts inactive-port drops and queue insertion failures only.
23. STP with real timers (Switch Sim Efficiency Disabled, STP (802.1D)): hello BPDUs every 2.0 s on designated ports of the root; non-root bridges relay a config BPDU on their designated ports when one arrives on the root port, with `message_age = floor(age_on_root_port + 1.5)`; a bridge whose root port stops receiving BPDUs for `max_age - message_age` (message age timer: 20 s for a bridge directly below the root, whose BPDUs carry `message_age = 0`; 19 s one hop further, where the relayed age is 1) declares itself root, starts hello, and the topology change procedure (TCN every 2 s until acknowledged by a config BPDU with the TCA bit); ports transition LISTENING (15 s) -> LEARNING (15 s) -> FORWARDING; during the topology change the filtering database ages at 15 s; performance checks: `2*(15-1) = 28 >= 20` and `20 >= 2*(2+1) = 6` pass; `Forward Delay = 10` fails (`18 < 20`) and ends the simulation. BPDU statistics `Bridge.BPDU Traffic Sent/Received (bits/sec)` count 280-bit config BPDUs (288 RST, 32 TCN).
24. Link failure with STP real timers: failing the root link of a non-root bridge disables the port (`make_disabled`), recomputes roles, and if it was FORWARDING a topology change is signalled; recovery sets the port BLOCKING and re-runs role selection via the message-age-expiry path.
25. Port cost: 10BaseT 100, 100BaseT 19, 1000BaseX 4, 10 Gbps 1 (formula value 0.8 truncated to 0 and clamped to the minimum 1), configured `Cost = 7` overrides. Table rates must compare exactly as doubles (a link of 1e8 + 1 bps falls through to the formula).
26. VLAN (Port-Based VLAN, Shared tree): access port PVID 10 and access port PVID 20 on the same switch never exchange frames (ingress passes, egress filters -> `Traffic Filtered`); a trunk port carrying VLANs 10 and 20 sends frames tagged (32 extra bits), an access port strips the tag; untagged frames on a trunk port are dropped (trunk PVID invalid); an ARP/IP packet from an RSM/IP module with `vlan_id` in the ICI is tagged by the output MAC using the ICI `vlan_tag`.

ARP
27. Default (`ARP Sim Efficiency` Enabled): no `arp_v2` packets are ever created; an IP packet to a next hop whose MAC is in the global table is sent immediately with `protocol_type 0x0800`; a next hop that no interface registered is destroyed, with one log line naming the address.
28. Efficiency disabled, host A (10.0.0.1) and B (10.0.0.2) on a switch: first IP packet A -> B at t = 0: cache entry {Pending, age 5.0, attempts 1, queue [pkt]}; a 224-bit `arp_v2` request (hardware type 1, protocol type 0x0800, lengths 6/4, opcode 1, dest hw -1) inside a 576-bit broadcast Ethernet frame with type 0x0806 is sent. B creates a Resolved entry for A (age 600) and replies unicast (opcode 2, same packet object). A's entry becomes Resolved and the queued packet is sent with `dest_addr = B's MAC`. Total resolution delay on 100BaseT through a store-and-forward switch with 2 us service: request `576/1e8 + d + 2e-6 + 576/1e8 + d`, reply the same, plus zero processing in ARP.
29. Queue limit: 12 packets to an unresolved next hop with `Maximum Queue Size = 10`: packets 11 and 12 are destroyed immediately; after resolution 10 packets are sent in FIFO order in one event.
30. Retry/expiry: next hop that never answers: requests at t = 0 and at every aging sweep where the pending age has reached <= 0 (with granularity 5 and wait time 5: t = 5, 10, 15 are retries 2, 3, 4; at the sweep at t = 20 attempts = 4 = limit so the entry and its packets are destroyed). Note the timer phase: the first sweep is scheduled by `arp_init` (the `arp_table` exit at time 0) as a self interrupt at that same time, so sweeps fall at t = 0, 5, 10, ... and retries happen on those boundaries, not exactly `Response Wait Time` after the request. **Corrected in this pass:** the earlier claim that a request issued at t = 3 is first retried at t = 10 is wrong. The sweep subtracts the granularity and retries as soon as the result is *not positive*, so the sweep at t = 5 already takes the wait of 5 down to 0 and sends the retry. A pending entry is retried on the first sweep boundary after it was created, whatever fraction of a granularity it has actually waited; with wait time == granularity the retries are at the next 4 - 1 = 3 boundaries and the entry dies on the fourth. Where a request lands exactly on a sweep boundary, the retry and the first request happen in the same instant and the entry reaches attempts = 2 straight away - see item 49.
31. Aging: a Resolved entry created at t = 0 (age 600, the default `Age Timeout`) with granularity 5 is removed on the sweep where its age reaches <= 0 (t = 600 if the sweeps are phase-aligned); any send or ARP frame from that IP resets the age to 600.
32. Replacement: `Cache Size = 2`, resolve X then Y, then send to Z: the resolved entry with the smallest remaining age is evicted (ties -> the later one in list order) to make room for Z's pending entry.
33. Multicast/broadcast next hop: IP packets to 224.0.0.x or the interface broadcast are sent with `dest_addr -1` without any cache interaction.
34. Interface with VLAN sub-interfaces: an IP packet with `minor_port = k` is sent with ICI `vlan_id = VID(k)`; a tagged frame arriving with a VID that maps to no sub-interface is dropped with a log; an untagged frame is treated as VLAN 1.

Determinism / kernel requirements derived from this spec
35. Same seed -> identical collision/backoff sequences: backoff draws must come from a per-MAC deterministic stream equivalent to OPNET's single default stream in event order (document which; OPNET uses the global default RNG, so our 1:1 comparison is statistical only).
36. Time-0 initialisation ordering: all begsim interrupts, then time-0 self interrupts in FIFO order across modules (MAC INIT/START, hub init/init2/dfr_off, ARP five steps, dispatch register/wait/init/spawn, BPE INIT_TIMER), then the hub's time-0 `Deference_Off` remote interrupts (third generation) which must reach every hub-attached MAC only after its `START` exit. Any reordering changes `hub_busy` detection, `address` publication and auto-address values; a test must assert the final published registry values and MAC addresses (0..N-1 in module order with no static addresses) are identical regardless of thread count.
38. End-of-reception event order: for every received frame the receiving module sees the stream interrupt before the receiver-busy falling-edge stat interrupt (hub FSM, section 6.2); a test with a hub and one transmitting station must pass through `wait -> dfr_on -> pk_send -> dfr_off -> wait` exactly once per frame.
37. Cross-module shared state (hub -> MAC `hub_busy`, `time_def_chng`, `frame_burst_status`; MAC -> neighbour MAC `frame_burst_status`) must be implemented as same-partition or ordered-message accesses so that partitioned execution yields bit-identical results.

Added by the fact-check pass (each anchored to a verified source fact)
39. Port cost formula edges `[disp.c]`: 4 Mbps -> 250, 16 Mbps -> 62 (Token Ring table rows), 10 Gbps -> 1 (clamped), 1 Gbps -> 4 (table, not the formula value 1); a rate of 1e8 + 1 bps misses the exact-double table compare and gets the formula result `(int)(100 / 5^log10(10.00000001))` = 19; FDDI port 19, WLAN port 500, TDMA port 65535.
40. ARP replacement among pending entries only `[arp.c]`: `Cache Size = 2`, two unresolved destinations X (attempts 1) and Y (attempts 3, i.e. two retries elapsed), then a packet to Z: Y is evicted (pending entry with the most attempts, strict `>` starting from 0) and its queued packets are destroyed; Z becomes Pending with attempts 1. With one Resolved and one Pending entry the Resolved one is always evicted first, regardless of ages.
41. Message-age timer bound `[bpe.c]`: Switch Sim Efficiency Disabled, hello 2, max age 20. STP: a root port's information expires `max_age - message_age` after the last BPDU (20 s directly below the root). RSTP: the same timer is `min(max_age - message_age, 3 x hello) = 6 s`, so a non-root RSTP bridge re-elects 6 s after its root port goes silent.
42. BPDU suppression by age `[bpe.c]`: a linear chain of bridges with real timers; the relayed `message_age` grows by exactly 1 per hop (`floor(0 + 1.0 + 0.5)` at the first hop, then `floor(k + 1.5)` = k + 1); the bridge whose outgoing age would be `>= max_age` (hop 20 with max age 20) sends nothing and clears `config_pending`. `Bridge.BPDU Traffic Sent (bits/sec)` on that port stays 0.
43. BPDU frame addressing `[bpe.c]` `[bsup.c]` `[mac.c]`: every config/RST/TCN BPDU leaves the bridge with `mac_request.src_addr` = the full 64-bit bridge identifier (priority << 48 | address), `dest_addr = -2`, `protocol_type = 1`; because switch-port MACs are promiscuous (`Default (Switch)` preset) the frame's `fields.src_addr` is that bridge id, not the port MAC's own address. A host MAC (not promiscuous) ignores the ICI `src_addr` and always stamps its own address.
44. Hub statistic bookkeeping `[hub.m]`: at `init` the hub writes the initial samples `Utilization = 0.0` and `Collision Count = 0.0` before any traffic; `collsn` writes `Collision Count` 1.0 twice; `hold` writes 1.0 once per additional receiver that goes busy; `pk_send` writes Traffic Received and Traffic Forwarded (bits/sec, packets/sec) `size, size, 1, 1` then four `0.0`; `destroy` writes only the two Received statistics (`size, 1` then `0.0, 0.0`). The time-0 `dfr_off` entry sets `defer_time = 0` (no link delay or IFS added) and schedules `Deference_Off` at exactly t = 0 to every client.
45. Single-port bridge `[mre.c]`: a switch with exactly one connected (used) port destroys every data frame in `forward` (no flooding), while BPDUs are still processed; `Bridge.Traffic Forwarded` stays 0.
46. Configuration symbol values `[disp.m]` `[bhdr.h]`: the parser must map `Spanning Tree Protocol` {STP (802.1D) = 0, RSTP (802.1w) = 2}, `Fast Start Mode` {Disabled = 0, Enabled = 1, Default = 2}, `Link Type` {Auto Detect = 0, Point-to-Point = 1, Shared = 2}, `Cost` {Link Speed Based = -1}, `Operational Mode` {Half Duplex = 0, Full Duplex = 1}; defaults `RSTP (802.1w)`, `Default`, `Auto Detect`, `Link Speed Based`, `Full Duplex`, and bridge defaults Priority 32768, BPDU Service Rate 100000, Packet Service Rate 500000, Max Age 20.0, Forward Delay 15.0, Hello 2.0, Aging 300.0, QoS Disabled / MWRR, VLAN `No VLANs` / `Shared`.
47. ARP attribute defaults and ranges `[arp.m]`: Cache Size 10 (5/10/25), Request Retry Limit 4 (2/4/6), Response Wait Time 5.0 (2/5/10), Age Timeout 600.0 (300/600/1000), Timer Granularity 5.0 (2/5/10), Maximum Queue Size 10 (5/10/25); `ARP Sim Efficiency` Enabled; the ICI templates `ip_mac_req` {dest_addr -1, protocol_type 0, vlan_id 0, src_mac_addr -1, hsrp_info NIL} and `ip_arp_ind_v4` {minor_port -1, tunnel_index -50} must start with exactly these values.
48. Frame size constants `[eth.pk]` `[arp.pk]` `[bpdu.pk]` `[tcn.pk]`: `ethernet_v2` = preamble 64 + fields 144 (+ tag 32); `arp_v2` = 16+16+8+8+16+48+32+48+32 = 224 with hardware/protocol length defaults 6 and 4; config BPDU 280 = 16+8+8+8+64+32+64+16+4x16, RST +8, TCN 32; so BPDU and ARP frames are always padded to 576 bits and an untagged 1500-byte payload frame is 12208 bits.

Added by the fixer pass (each one a defect a reviewer found, now a regression test)
49. Port rows of the switch node model `[nd:switch]`: on a four-port switch P0 is an edge port
    and forwards at t = 0, while P1..P3 are not and reach FORWARDING only after two forward
    delays (t = 4.0 s with `Switch Sim Efficiency`), passing through LEARNING at t = 2.0 s. A
    broadcast offered into a converging triangle of switches is filtered, never duplicated.
50. Administrative status as an override `[disp.c]` `[bsup.c]`: a port with `Status = Disabled`
    (or `Operational Status = Down`) is inactive, so a failure or recovery interrupt of its node
    is ignored for that port - it stays `DISABLED` with role `Disabled`, nothing is flooded out
    of it - while the other ports of the same switch recover normally.
51. Two ports of one bridge on one LAN `[bpe.c]`: with both ports on the same hub, the port with
    the lower identifier stays Designated and forwards, the other ends `Backup`/`BLOCKING`, and a
    broadcast crosses the shared segment exactly once in each direction.
52. A flapping port `[bpe.c]`: a non-edge port that fails and recovers starts at BLOCKING, goes
    through LISTENING and LEARNING again and forwards exactly two forward delays after the
    recovery - no timer of the failed port survives it.
53. BPDU contents on a root port `[bpe.c]` `[bsup.c]`: the RST BPDU a downstream bridge sends on
    its root port carries the *upstream* bridge's identifier, port identifier and root path cost,
    and the frame's `fields.src_addr` is the bridge identifier only because the port MAC is
    promiscuous - a port MAC with `Promiscuous Mode = Disabled` stamps its own address, because
    the BPDU's `mac_request` ICI sets only `dest_addr`, `src_addr` and `protocol_type`.
54. Statistics `[mac.c]`: a switch port MAC writes one `Ethernet.Delay (sec)` sample (local and
    global) per received BPDU; an unconnected port MAC registers no statistic at all; a coax MAC
    publishes `Ethcoax.Frame Waiting` and none of the three burst statistics.
55. Addresses `[aa.c]`: the automatic pool is resolved from the `MAC Parameters.Address`
    attributes as they stand when it is first used, so a scenario that configures an address
    after attaching the link gets that address, with the same result for 1, 2 and 4 partitions
    and any thread count; once resolved the pool is frozen and a registration that would change
    a record ends the simulation.

Added by the `arp` implementation pass (each one is a test in `sim/modules/arp/tests`)

56. Sweep-boundary coincidence `[arp.c]`: a packet for an unresolved next hop that arrives in the *same instant* as an ageing sweep produces two requests, because the entry is created with `age := Response Wait Time` and the sweep of that instant takes it straight to 0. Which of the two events runs first is a property of the kernel's event order, not of ARP: our kernel's total key is (time, priority, source module, sequence), so the stream interrupt from IP (lower module objid) runs before ARP's own self interrupt, whereas the reference simulator's FIFO-by-scheduling-order would run the sweep first (it was scheduled a granularity earlier) and send only one request. Either order is deterministic and partition-independent; the counts differ. A validation scenario must not place traffic on a sweep boundary, and a future kernel change to FIFO ordering would flip this case.
57. Entry-update sentinel collisions `[arp.c]`: an entry can never be given the IP address 0.0.0.0 and a learnt MAC address can never be reset to "unset" (section 13.4). A resolution request for 0.0.0.0 therefore creates one dead entry per packet.
58. Age truncation `[arp.c]`: `Timer Granularity = 2.5` with `Age Timeout = 600` gives the age sequence 600, 597, 594, ... (the subtraction is in double and the result truncates). `Age Timeout = 600.7` still starts at 600.
59. Lower-layer discovery keys `[arp.c]`: the generic interface search is `mac_if = "TRUE"`, and all three lower-layer searches are restricted to stream neighbours (section 13.3). A model whose ARP has two adjacent `protocol = "mac"` processes ends the simulation, and so does a node with no IP process or with more than one (our wording, not the reference's: see section 15 item 23).
60. Unused interface `[arp.c]`: when no interface's `port_num` matches IP's outgoing stream index, ARP finishes initialisation with no interface record, never starts its sweep and never sends anything. The real model would dereference the missing record if IP did send something down; a port should destroy the packet.
61. Reply addressing `[arp.c]`: the reply's `src protocol addr` is the *target* address of the request, not the interface's primary address, so a request for a secondary or sub-interface address is answered from that address. The reply is a unicast to the requester's MAC and reuses the request packet object.

---

## 16b. Adaptations the NetLab implementation needs (and why)

These are deliberate differences between the studied model and `sim/modules/ethernet`. They do not
change any observable quantity of a scenario; where one could, it is named.

1. **Equal-time event order.** The real kernel orders simultaneous interrupts by *generation*
   (every module's first time-0 self interrupt runs before any second one). Our kernel's total
   order is `(time, priority, source module, sequence)`, so all time-0 events of a
   lower-numbered module run before those of a higher-numbered one. Three consequences:
   - the MAC's `INIT` and `START` only advance on their own self interrupt (a hub's time-0
     `Deference_Off` can arrive earlier) and their enter executives run once per entry;
   - a switch node creates its port MACs before the queue module that runs the bridge
     processes, so every port MAC is operational before the spanning-tree entity sends its
     first BPDU;
   - hub attachment is detected by asking the process registry whether the node behind our
     transmitter runs `protocol = "eth_hub"`, instead of reading the `hub_busy` cell the hub
     writes into its clients during its own initialisation. The answer is the same.
   A MAC that is still initialising takes a packet off its input stream and drops it (with a log)
   rather than leaving the stream's FIFO out of step with the interrupts.
2. **Automatic addresses.** The registrations are collected before the run and the whole pool is
   resolved in one pass over them in module order, which is the traversal order the real
   allocation walks, so the result does not depend on how far each partition has got through its
   time-0 interrupts. A registration arriving after the pool was resolved ends the simulation.
3. **Shared cells.** `op_ima_obj_svar_get` has no equivalent in our KP layer, so a hub and its
   clients (and a bus medium and its taps) share `MacSvars` cells. They must therefore live in
   one partition, which the hub and the medium enforce by ending the simulation otherwise. The
   same holds for the one cell a MAC reads out of another MAC directly: the frame-burst status
   of a *direct* half-duplex neighbour (section 5.5, `process_interrupts`). Only a 1 Gbps half
   duplex MAC ever reads it, so only that case binds the neighbour's cell and requires the two
   MACs to share a partition; an ordinary full-duplex point-to-point link may cross partitions.
4. **Transmitter abort.** `op_ima_obj_command (tx_channel, "abort")` is replaced by a forced
   remote interrupt into the transmitter process, which has the same synchronous effect: the
   remainder of the frame is not transmitted and the far receiver is told after one propagation
   delay, so its `busy` statistic falls there and the truncated frame is destroyed.
5. **Sizes.** Our packet formats carry the field *values* with natural widths (an address is an
   int64 because the reserved values are negative and a bridge identifier needs 64 bits) and the
   *size* of a frame or BPDU is set explicitly to the number of bits this document lists
   (208/240 for the Ethernet header, 280/288/32 for the BPDUs), instead of OPNET's structure
   fields whose declared widths produce those numbers.
6. **Backoff draws** come from the per-process random stream rather than OPNET's single default
   stream, so a comparison against the real simulator is statistical, as section 16 item 35 says.
7. **Bridge address** selection has no "if the candidate is taken, try the next port and then
   count down from 2^48-1" fallback: port MAC addresses are unique, so the fallback could only
   trigger on duplicate *configured* addresses, which stays fatal, and a search that depended on
   the order in which bridges initialise would make a partitioned run differ from a sequential
   one.
8. **The coax deference process** times the interframe gap in the two parts IEEE 802.3 clause
   4.2.3.2.1 defines, with `interFrameSpacingPart1` as an attribute in bit times. 802.3 clause
   4.2.7.2 puts that length "in the range of 0 to 2/3 of interFrameSpacing" and the 2/3 carrier
   reset is a *recommended optional* measure in a NOTE rather than a requirement; our default is
   **0**, which is inside the range and is what the studied process does - its `SPACING` state
   switches off both statistic-wire interrupts for the whole gap and its release is then taken on
   a waiting frame whatever carrier sense says. The consequence that matters is the same either
   way: a carrier that reaches a tap at exactly the instant the gap expires does **not** take the
   transmission away from the station, because that instant is the end of Part 2 and 4.2.3.2.1 a)
   says transmission is then initiated independent of carrier sense. With a non-zero Part 1 we
   apply the carrier reset unconditionally and do not implement 802.3's `wasTransmitting`
   exemption (a station that was itself the transmitter waits out Part 1 without resetting it);
   at the shipped default of 0 the exemption is unreachable, and a scenario that configures a
   non-zero Part 1 should know it is not modelled.
9. **The coax deference process** has the studied model's seven states and both of its input
   wires since 2026-12-17 (`sim/docs/ethernet.md`, "The coax deference process"). Three
   transitions still read differently from the studied model's and all three follow from our
   kernel's statistic wires rather than from any decision about Ethernet: our carrier sense is a
   0/1 level where the studied model's counts the receptions overlapping at the tap, our input
   levels are updated on delivery rather than on the source's write, and a disabled statistic
   interrupt drops the level update with it. `interframe spacing part1` is ours and has no
   counterpart; at its default of 0 the gap behaves as the studied model's does.
10. **Not implemented** (hooks only): QoS output queues, MSTP/PVST/LACP, SAR segmentation between
   different MAC types, HSRP virtual MACs, bgutil, IPX, packet-analyzer capture and the
   spanning-tree info file written at endsim.

## 17. Open items / not verified

- `eth_hub_txdel_bgutil` (the `txdel model` named by all Ethernet link models) exists in no model tree and nowhere under the Windows install directory; it is precompiled. Behaviour assumed identical to `dpt_txdel_bgutil` (`size / data rate`). Confirm with an ODB trace in the VM (transmission end time of one frame) before claiming 1:1.
- The mapping of the link `delay` symbol `Distance Based` to the sentinel 1e15 s is verified only through the propagation-stage source, not in the link files (they store the symbol name).
- RSTP details (section 12.5) were read but not traced against an OPNET run; the proposal/agreement timing on point-to-point links should be spot-checked with an ODB trace in the VM.
- Hub statistics were seen registered locally only (`OPC_STAT_LOCAL`); whether the hub node also publishes global variants was not checked.
- The exact module traversal order OPNET uses for time-0 begsim/self interrupts (which fixes auto-assigned MAC values, section 2) is assumed to be node order then module order; verify against a run with three stations and `Address = Auto Assigned`.
- QoS (section 11.5), MSTP, PVST, LACP, bgutil, HSRP virtual MACs, SITL, IPX and IPv6 ND paths are described only as hooks.
- The exact OPNET capture-mode semantics ("bucket/default total/sum_time", the 1.0-then-0.0 write pattern) belong to the results module; this spec only records the write sequences.

Still open after the `arp` implementation pass (ARP only):

- HSRP: `arp_is_local_virtual_address` and the `hsrp_info` ICI field are implemented as hooks only (the field is carried through, the virtual-address lookup always says "no"). It needs the `rrp/hsrp_group` model, a later wave.
- Group (aggregate) interfaces: the real search walks the member streams of a group interface and writes the MAC address into the matching member record, for the link-aggregation protocol to pick up. Our match is on the group interface's own port number, and the member table does not exist yet. Needs the LACP model.
- Dual-MSFC "ALT" interfaces (`RSM-ALT`): recognised in the real `arp_init` as a second interface whose addresses ARP also answers for. Not implemented; needs the RSM/MSFC node models.
- The simultaneous-event order of a sweep and an IP arrival differs from the reference simulator's FIFO order (item 49). This is a kernel-level property, not an ARP one; it should be settled when the kernel's ordering is compared against an ODB trace.
- Timings in acceptance test 28 were verified only in their structure (zero ARP processing delay, one medium latency per frame, resolution = two latencies). The absolute figures need the `ethernet` module's MAC and switch; the ARP tests use a parametrised stand-in whose one-way latency is the stream delay.
- HSRP: see the first bullet above; otherwise every fatal path of the model is covered end to end (the single-ip-process check, the two "more than one lower layer" checks, the unrecognised module-data record, the empty cache and the refused timer attributes).

Resolved since the first draft (now verified, no longer open): auto-address allocation order (`[aa.c]`), `Propagation Speed` default (175,500,000 m/s), the complete hub transition graph including `init2 -> dfr_off` and the unforced `dfr_on`/`pk_send` states, ARP `Age Timeout` default (600 s, not 300), per-VLAN statistic group name (`VLAN.*`, not `Switch.*`), ARP's module interrupt attributes (begsim on, endsim off), the generic lower-layer discovery key (`mac_if = "TRUE"`), the absence of proxy/gratuitous ARP and DAD, and the integer/double age arithmetic.

Fact-check pass (independent, against `~/opnet_std/std` and the second tree): re-verified the MAC constants, interrupt-code enum order, FSM state names/counts of `ethernet_mac_v2` (13 states), `ip_arp_v4` (6), `bridge_dispatch_v2` (5), `bridge_mac_relay_entity_v2` (4), `bridge_protocol_entity` (4), the ARP transition order, all ICI field names/types/defaults, packet field sizes (`ethernet_v2`, `arp_v2`, `bpdu_format`, `tcn_bpdu`), the hub IFS values and both collision-count writes, filtering-database hash size and strict `>` aging, BPE timer-code layout, message-age formula, performance checks, RSTP flag bits and `min(.., 3 x hello)` timer, port-cost table, bridge-address prefix, auto-address constants, `Switch Sim Efficiency` default and overrides, the binary attribute defaults of the MAC, ARP and dispatch process models and the link `Propagation Speed` symbol table. Corrected in this pass: 10 Gbps path cost is 1 (clamped), not 2; `Propagation Speed` default wording (9.1); ARP `Request Retry Limit` / `Maximum Queue Size` symbol sets; test 23 message-age expiry (20 s next to the root); test 30 timer phase (first sweep at the `arp_init` time, not + granularity).
