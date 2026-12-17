# Node models: reading the reference's device structure

A protocol module is only half of a device. The other half is the *node model* -- which modules a
router, switch, workstation or server contains, what process model each one runs, and how the
packet streams and statistic wires between them are indexed. A process model that is right in
every state and transition still does nothing useful in a node wired differently from the one the
reference ships.

This document records how that structure is obtained, what the first thirty-one devices turned out
to contain, and what we are missing before we can build them.

## 1. How the structure is read

The reference's node models are binary (`MIL_3_Tfile_Hdr_`), and no text converter ships with the
installation. The reference's own **External Model Access** API provides one anyway:
`Ema_Model_Code_Gen` reads any model and emits a C program that *recreates* it. Running that over
a node model yields its complete structure as source.

The driver and the extractor live outside this repository, under `~/netlab-oracles/opnet/ema/`,
because the generated program is the reference's own output and may not enter the product. What
enters the product is what the extractor prints: the module list, the process model each module
runs, the stream wiring with its source and destination indices, the statistic wires with their
source statistic and destination instat index, the transmitter and receiver channel counts, and
the number of promoted attributes. Those are structural facts of the same kind as the packet field
layouts and pipeline-stage orderings that `CONTRACT.md` already admits, and they are
re-implemented in our own code, never copied.

## 2. The thirty-one devices read so far (2026-12-18)

"modules" counts processors and queues; transceivers are counted separately because they are
distinct object kinds in the reference (`OBJ_ND_PT_TX`, `OBJ_ND_PT_RX` and the bus and radio
equivalents), not processors running a model.

| node model | modules | tx/rx | streams | stat wires | promoted attrs |
|---|---|---|---|---|---|
| `atm4_ethernet2_gtwy_adv` | 50 | 12 | 102 | 4 | 89 |
| `ethernet4_slip8_gtwy_adv` | 26 | 24 | 70 | 8 | 84 |
| `ethernet4_switch_with_layer3_adv` | 24 | 8 | 50 | 8 | 87 |
| `ethernet16_bridge_adv` | 17 | 32 | 64 | 32 | 21 |
| `ethernet16_switch_adv` | 17 | 32 | 64 | 32 | 21 |
| `fddi16_switch_adv` | 17 | 32 | 64 | 0 | 21 |
| `tr16_switch_adv` | 17 | 32 | 64 | 0 | 21 |
| `ip32_cloud_adv` | 16 | 64 | 92 | 0 | 70 |
| `serial4_hub_adv` | 16 | 8 | 34 | 0 | 72 |
| `ethernet_cache_server_adv` | 12 | 2 | 24 | 2 | 69 |
| `ethernet_server_adv` | 12 | 2 | 24 | 2 | 68 |
| `ethernet_wkstn_adv` | 12 | 2 | 24 | 2 | 66 |
| `ethernet_printer_adv` | 11 | 2 | 22 | 2 | 67 |
| `ppp_server_adv` | 10 | 2 | 20 | 0 | 66 |
| `ppp_wkstn_adv` | 10 | 2 | 20 | 0 | 65 |
| `ethernet8_bridge_adv` | 9 | 16 | 32 | 16 | 13 |
| `atm4_crossconn_adv` | 7 | 8 | 19 | 0 | 2 |
| `atm8_cloud_adv` | 7 | 16 | 27 | 0 | 2 |
| `ethcoax_station_adv` | 5 | 0 | 6 | 5 | 4 |
| `ethernet4_bridge_adv` | 5 | 8 | 16 | 8 | 9 |
| `ethernet4_layer4_switch_adv` | 5 | 8 | 16 | 8 | 9 |
| `ethernet4_switch_adv` | 5 | 8 | 16 | 8 | 9 |
| `ethernet_lan_probe_adv` | 5 | 2 | 8 | 2 | 38 |
| `ethernet_station_adv` | 4 | 2 | 12 | 2 | 4 |
| `fr32_cloud` | 3 | 64 | 67 | 0 | 4 |
| `fr4_station_adv` | 2 | 8 | 10 | 0 | 7 |
| `ethernet16_hub_adv` | 1 | 32 | 32 | 16 | 0 |
| `ethernet4_hub_adv` | 1 | 8 | 8 | 4 | 0 |
| `fddi4_hub_adv` | 1 | 8 | 8 | 0 | 0 |
| `ip_vpn_config` | 1 | 0 | 0 | 0 | 1 |
| `tr4_hub_adv` | 1 | 8 | 8 | 0 | 0 |

**FDDI and Token Ring switch with our bridge.** `fddi16_switch_adv` and `tr16_switch_adv` have
the same seventeen-module shape as `ethernet16_switch_adv` and run the very same
`bridge_dispatch_v2` as their switch module; only the per-port MAC differs (`fddi_mac_v4`,
`tr_mac_op_v2`). Our bridge and spanning tree therefore already cover three media, and what those
two devices need from us is a MAC, not a switch.

The installation holds **404** `.nd.m` files in all (inet 62, umts 25, ethcoax 24, bridges 24,
ethernet 23, ip 22, fc 18, tr 15, atm 14, frelay 13, lane 10, fddi 10, and the rest).

## 3. What the ethernet devices confirmed, rather than revealed

The ethernet family's node structure was already studied by hand and written into
`spec-ethernet-arp.md`. The extraction is first of all a check on that document, and it holds on
every point but one:

| recorded in the spec (section 2) | what the extraction found |
|---|---|
| the hub: receiver `n` channel 0 into hub stream `n`, hub stream `n` out to transmitter `n` | exactly that, for all four ports of `ethernet4_hub_adv`, plus the receiver's `busy` into instat `n` |
| the switch: MAC source stream 1 to dispatch destination stream `n`, dispatch source stream `n` back to MAC destination stream 1 | exactly that, for all four ports of `ethernet4_switch_adv` and `ethernet4_bridge_adv` |
| the switch, same line: "stream 0 of each MAC is towards its transceivers" | **WRONG** -- it is stream 2, and this change fixes both the line and the builder (below) |
| the workstation's `hub_rx_0_0` / `hub_tx_0_0` port naming | exactly those names in `ethernet_wkstn_adv` and `ethernet_server_adv` |
| the coax MAC: stream 0 the bus transceivers, stream 1 the higher layer (section 16) | exactly that in `ethcoax_station_adv`, with its three instat indices too |

`EthBuilder::add_hub` matched `ethernet4_hub_adv` in every stream index and statistic wire
already, and so did the statistic wires of `add_station` and `add_switch`: the transmitter's
`busy` into the MAC's instat 0 and the receiver's into instat 1, which is what
`kTransmittingInstat` and `kReceivingInstat` have always been.

### The one thing the spec had wrong, and this change fixes

The spec's stream convention for the switch (section 2) said "stream 0 of each MAC is towards its
transceivers", marked `[nd:switch]`, and the builder followed it. The model says otherwise. Its
four receiver-to-MAC streams each carry source index 0 and destination index **2**, and its four
MAC-to-transmitter streams carry source index **2** and destination index 0:

| stream | source index | destination index |
|---|---|---|
| receiver channel 0 into MAC `n` | 0 | **2** |
| MAC `n` out to transmitter channel 0 | **2** | 0 |
| MAC `n` to the dispatch | 1 | `n` |
| dispatch to MAC `n` | `n` | 1 |

So the transceivers are on MAC stream **2**; stream 1 is the dispatch, and on a station stream 0
is the higher layer. `ethernet4_bridge_adv` is wired identically. `add_station` and `add_switch` now
use `kMacHigherLayerStream = 0` and `kMacTransceiverStream = 2`, and the spec line is corrected.

Nothing behavioural rested on it, which is why the error outlived every suite: both the MAC and
the bridge find a transceiver stream by asking whether the module at its far end is one
(`out_stream_to_transceiver` in `topology.cpp`), never by index. The coax MAC (`eth_mac_v2`) is
the exception -- its streams are fixed at 0 for the bus and 1 for the higher layer and ARE read by
number -- so `add_coax_station` keeps its own numbering, and a test case pins that it does.

### The coax station confirms the spec, and our own constants

`ethcoax_station_adv` agrees with `spec-ethernet-arp.md` section 16 in every respect that can be
compared. Its MAC leaves stream **0** for the bus transmitter and stream **1** for
`eth_mac_intf`, and the bus receiver arrives on stream 0 -- the opposite of the point-to-point
station, and the reason `add_coax_station` must not be renumbered with it. Its three input
statistic wires arrive on instat **0** (the deference variable), **1** (the receiver's collision
status) and **2** (the transmitter's `busy`), which is exactly what `kBusDeferenceInstat`,
`kBusCollisionInstat` and `kBusTransmittingInstat` have always been.

One structural difference is a recorded design choice rather than a finding. In the reference the
carrier and collision state comes from the station's own bus receiver, driven by the link's
pipeline stages; we compute it in one medium process per segment (`ethernet.md` section 3), so two
of a coax station's input wires leave a module of the medium's node. A per-node comparison cannot
see them, and the test says so rather than quietly leaving them out.

### Open question: the station's four channels

`ethernet_station_adv`'s single transmitter and receiver each declare **four channels**, and all
four are wired: `hub_rx0[0..3]` into MAC streams 2..5, and MAC streams 2..5 out to
`hub_tx0[0..3]`. Our `add_station` builds one channel and one stream each way.

The spec says the MAC reads "channel 0 of the point-to-point transmitter" and finds its
transceiver streams as those whose remote index is 0, so channel 0 is the only one the described
behaviour touches, and a one-channel station is equivalent for everything measured so far. Why the
shipped station declares four, and whether any traffic can reach channels 1 to 3, is not settled
here and is not yet answered by anything we have read. It is recorded as open rather than
dismissed.

### Transceiver naming is not consistent in the reference

`ethernet4_hub_adv` and `ethernet_station_adv` name their ports `hub_tx0` / `hub_rx0`;
`ethernet4_switch_adv` names them `hub_tx_0` / `hub_rx_0`; `ethernet_wkstn_adv` and
`ethernet_server_adv` name them `hub_tx_0_0` / `hub_rx_0_0`; `ethernet4_switch_with_layer3_adv`
names them `eth_tx_0` / `eth_rx_0`. Our builder's single `{prefix}_{tx|rx}_{index}` form matches
the switch's. No behaviour depends on the name -- the MAC finds its neighbours at run time, by
stream index, not by name (`spec-ethernet-arp.md` section 5.4) -- so this is noted, not fixed.

## 4. The process models these devices need, and the twenty-five we do not have

The thirty-one devices name **44** process models between them. We have 19 of them. The
twenty-five we lack, with how many of them need each:

| process model | devices | what it is, as far as the node structure shows |
|---|---|---|
| `dhcp_mgr` | 11 | the DHCP module, present in every host and both gateways |
| `oms_resource_manager` | 6 | the resource manager on the gateways and the LAN probe |
| `server_mgr` | 6 | the `CPU` module of every host (`ethernet_wkstn_adv` and the three servers) |
| `igrp` | 5 | IGRP, alongside `rip` and `eigrp` on the gateways |
| `ip_system_management` | 5 | the `sysmgt` module of the gateways and layer-3 switches |
| `legacy_protocols` | 4 | the `legacy` module of the same devices |
| `rrp_mgr` | 3 | the `rrp` module of the same devices |
| `ams_atm_layer_v3`, `ams_atm_sw_v3`, `ams_atm_trans_v3`, `ams_aal_disp_v3`, `ams_atm_call_control`, `ams_atm_signaling` | 3 each | the ATM stack of the gateway, the cross-connect and the ATM cloud |
| `ams_atm_rte` | 2 | ATM routing, on the cross-connect and the cloud |
| `ams_ipif_v4` | 1 | the ATM gateway's IP interface |
| `frms_frad_mgr_v2`, `frms_traf_gen` | 1 each | the Frame Relay station's FRAD and generator |
| `frms_cloud_switch`, `frms_trans_v2`, `frms_mgmt_v2` | 1 each | the Frame Relay cloud |
| `fddi_mac_v4` | 1 | the FDDI switch's per-port MAC |
| `tr_mac_op_v2` | 1 | the Token Ring switch's per-port MAC |
| `fddi_hub_proc` | 1 | the FDDI hub |
| `tr_hub_proc` | 1 | the Token Ring hub |
| `ip_vpn_config` | 1 | the VPN configuration node |

The `ams_*` and `frms_*` entries are not gaps in the same sense. The reference's ATM directory
holds twenty `ams_*` process models and its Frame Relay directory five `frms_*`, and we implement
both layers under our own names: `atm_switch` and `atm_uni`, `fr_access` and `fr_switch`. For ATM
that is recorded -- `atm.md` section 15a states that our two models are this port's own split of
the reference's ATM layer, with no `.pr.m` counterpart by name. For Frame Relay it is NOT
recorded, and section 4a below is what the reading found there.

Thirteen are genuine absences: the eight manager and routing models at the top of the table, plus
the four media models (`fddi_mac_v4`, `tr_mac_op_v2`, `fddi_hub_proc`, `tr_hub_proc`) and
`ip_vpn_config`. `dhcp_mgr` and `server_mgr` block the most devices.

## 4a. A second disagreement, found and NOT yet fixed: the FRAD's stream layout

`framerelay.md` records "`fr_access` stream layout: stream 0 is the higher layer; port *p* is
stream *p* + 1", and `access.cpp` implements exactly that -- it reads `op_intrpt_strm()` and
treats 0 as the higher layer and `strm - 1` as the port index.

`fr4_station_adv` is wired the other way round. Its FRAD module reaches port *p* on stream *p*
(0 to 3) and its application on stream **4**, the port count:

| stream of the FRAD | goes to |
|---|---|
| 0 .. N-1 | port transmitter *p* channel 0 |
| N | the application module |

and inbound, port receiver *p* channel 0 arrives on FRAD stream *p*.

This is worse than the ethernet case rather than better. There the index was decorative, because
the MAC discovers its transceiver stream by what is at the far end; here `fr_access` reads the
number, so the numbering is load-bearing and correcting it means changing the process model and
the builder together. It is therefore left for its own change rather than folded into this one,
and `framerelay.md` section 2 should not be trusted on this point until then.

Note also that `framerelay.md` does not record what `atm.md` section 15a does for ATM: our
`fr_access` and `fr_switch` are not the reference's models by name either -- it has
`frms_frad_mgr_v2`, `frms_cloud_switch`, `frms_traf_gen`, `frms_trans_v2` and `frms_mgmt_v2`.

## 5. What this does not yet do

- Only 31 of 404 node models have been read. The extraction is mechanical and the rest is a matter
  of running it, but the census above is not the library.
- Only the four ethernet devices our builder makes are enforced by a test. The `[node]` cases of
  `netlab_ethernet_tests` (`tests/test_node_agreement.cpp`) pin `ethernet4_hub_adv`,
  `ethernet4_switch_adv` and `ethernet_station_adv` module for module, stream for stream and
  statistic wire for statistic wire, exact in both directions, and a fourth case holds
  `ethcoax_station_adv`'s fixed numbering apart from the point-to-point renumbering. The other
  twenty-seven devices in the table are recorded here and nowhere else.
- The promoted attributes, which are a device's whole configuration surface (84 on the ethernet
  gateway, 87 on the layer-3 switch), are counted here but not extracted field by field.
