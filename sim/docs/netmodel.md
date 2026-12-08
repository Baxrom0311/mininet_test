# netmodel: nodes, links, transceivers and the transceiver pipeline

Library `netlab_netmodel`, namespace `netlab::netmodel`, module dir `sim/modules/netmodel`.
Depends on `core`, `kernel`, `packet`, `rng`, `results`, `model`.

This document is a behaviour specification written from a study of the real OPNET Modeler 14.5
installation (standard model library: node models `*.nd.m`, support code `*.ex.c`, headers,
the simulation kernel DLL's string table, and the default point-to-point / bus pipeline stage
sources) plus the public documentation concepts. Nothing here is copied; everything was
re-derived and is implemented independently. Items marked **[verified]** were read off the real
install; **[inferred]** means reconstructed from documentation knowledge or partial evidence
and may deviate from OPNET in detail.

## 1. What a transceiver pipeline is

In OPNET a packet does not simply "take `size/rate + delay`" to cross a link. Every transmission
is pushed through an ordered list of small procedures (the *pipeline stages*). Each stage reads
and writes named slots of a per-transmission record (the *transmission data attributes*, TDA)
that travels with the packet copy. Stages are replaceable per link / per channel by naming a
different procedure in the link or transceiver attributes (`txdel model`, `propdel model`,
`error model`, `ecc model`, ... **[verified]**). There are three families: point-to-point,
bus and radio.

Our design keeps that shape: `TransmissionData` is the TDA record, every stage is a C++
function object (`std::function`) taking `(TransmissionData&, const StageContext&)`, and a
pipeline is a struct of stages (`PtpPipeline`, `BusPipeline`, `RadioPipeline`) with
`default_*()` factories producing the standard behaviour. Users can replace any stage.

### 1.1 Point-to-point pipeline **[verified: default stage sources]**

| # | Stage | Runs at | Reads | Writes |
|---|---|---|---|---|
| 0 | `txdel` | start of transmission, tx side | packet total size (bits), **tx channel** `data rate` | `tx_delay` = size / rate |
| 1 | `propdel` | start of transmission, tx side | **link** `delay`; if `delay` is the *distance based* sentinel: Euclidean distance between the two **node** positions (x, y, z) / **link** `propagation speed` | `prop_delay` |
| 2 | `error` | end of reception, rx side | **link** `ber`, packet size | `num_errors` (binomial number of bit errors; BER 0 -> 0 errors, BER >= 1 -> all bits; BER > 0.5 is solved as "correct bits" and inverted) |
| 3 | `ecc` | end of reception, rx side | **receiver** `ecc threshold`, `num_errors`, size, node-failure flag | `accept` = !failed && (size == 0 \|\| num_errors / size <= threshold) |

Timeline (kernel behaviour, **[verified]** from TDA slot names `START_TX`, `END_TX`,
`START_RX`, `END_RX`): `start_rx = start_tx + prop_delay`, `end_tx = start_tx + tx_delay`,
`end_rx = end_tx + prop_delay`. Error and ecc run at `end_rx`; an accepted packet is forwarded
on the receiver's output stream (stream index = channel index) at `end_rx`. A rejected packet is
destroyed and counted in `packet loss ratio`.

### 1.2 Bus pipeline **[verified: default stage sources]**

| # | Stage | Reads | Writes |
|---|---|---|---|
| 0 | `txdel` | tx channel `data rate`, size | `tx_delay` |
| 1 | `closure` | - | `closure` = true for every receiver on the bus (default: all stations reach all others) |
| 2 | `propdel` | **bus** `delay` (seconds *per unit distance*), tx-rx tap distance | `prop_delay = delay * distance` |
| 3 | `coll` | the packet already arriving at the rx channel and the newly arriving one | both `num_colls` += 1, except when the previous packet ends exactly now (back-to-back is not a collision) |
| 4 | `error` | bus `ber`, size | `num_errors` (same algorithm as ptp) |
| 5 | `ecc` | receiver `ecc threshold`, `num_colls`, node-failure flag | `accept` = colls == 0 && !failed && error ratio <= threshold |

The transmitter broadcasts to every receiver channel attached to the bus (including receivers in
the transmitter's own node, which is how Ethernet carrier sense works). `coll` runs on the
receiving side whenever a reception starts while another is in progress on the same rx channel.

### 1.3 Radio pipeline **[verified order from the transmitter/receiver attribute lists;
stage behaviour inferred]**

Transmitter side (attributes in this order: `rxgroup model`, `txdel model`, `closure model`,
`chanmatch model`, `tagain model`, `propdel model`), receiver side (`ragain model`,
`power model`, `bkgnoise model`, `inoise model`, `snr model`, `ber model`, `error model`,
`ecc model`).

| # | Stage | Side | Default behaviour (ours) | Writes |
|---|---|---|---|---|
| 0 | `rxgroup` | tx, once at start | every radio receiver channel in the network is a candidate (option: exclude same-node receivers) | receiver group |
| 1 | `txdel` | tx | size / tx channel data rate | `tx_delay` |
| 2 | `closure` | tx, per candidate rx | distance <= optional max range; optional Earth-curvature line-of-sight when both altitudes > 0 | `closure` |
| 3 | `chanmatch` | tx, per rx | frequency bands do not overlap -> `Ignore`; overlap and same data rate, same spreading code, same modulation (and rx `packet formats` accepts the format) -> `Valid`; overlap otherwise -> `Noise` | `match` |
| 4 | `tagain` | tx, per rx | 0 dB (isotropic) | `tx_gain_db` |
| 5 | `propdel` | tx, per rx | distance / c at start and at end of transmission (mobility aware) | `start_dist`, `end_dist`, `prop_delay`, `end_prop_delay` |
| 6 | `ragain` | rx | 0 dB (isotropic) | `rx_gain_db` |
| 7 | `power` | rx | `P_rx = P_tx * G_t * G_r * (lambda / (4 pi d))^2 * overlap`, lambda from the tx band centre, `overlap` = fraction of the tx band inside the rx band; d == 0 -> no path loss | `rcvd_power_w` |
| 8 | `bkgnoise` | rx | `(noise figure - 1) * 290 K * k_B * rx bandwidth + 1e-26 W/Hz * rx bandwidth` **[verified constants: k_B = 1.379e-23, background temperature 290, ambient 1e-26 in the std headers]** | `bkg_noise_w` |
| 9 | `inoise` | rx, on every arrival/departure at the channel | sum of received power of the other packets currently arriving on the same rx channel (valid and noise ones) | `noise_accum_w` |
| 10 | `snr` | rx, per segment | `10 log10(P_rx / (bkg + inoise))` | `snr_db` |
| 11 | `ber` | rx, per segment | modulation curve lookup at `snr_db + processing gain` | `ber` |
| 12 | `error` | rx, per segment | binomial(segment bits, ber), accumulated | `num_errors`, `actual_ber` |
| 13 | `ecc` | rx, at end_rx | `match == Valid` && !failed && error ratio <= rx `ecc threshold` | `accept` |

A *segment* is the interval of a reception during which the interference set is constant.
Whenever another packet starts or ends arriving on the same rx channel, the current segment of
every in-progress reception is closed (snr -> ber -> error over the bits of that segment) and a
new one starts with the updated noise. Noise packets are never delivered; ignore packets do not
reach the receiver at all.

Modulation curves (`ModulationCurve`) are tables of `(snr_db, ber)` points with log-linear
interpolation; built-in curves are the textbook formulas (`bpsk`, `qpsk`, `dpsk`, `fsk`, `msk`,
`qam16`, `qam64`) and are **not** OPNET's shipped tables (which we did not copy). Users can add
their own tables by name.

## 2. Attributes **[names verified from node models and kernel strings; defaults partly verified]**

### 2.1 Point-to-point / bus link
| Attribute | Type | Default (ours) | Notes |
|---|---|---|---|
| `data rate` | bits/s | from the link model `rate_bps` | 0 means "use the transmitter channel rate" |
| `delay` | seconds | link model `delay`; *distance based* when the link attribute `distance based` is true | bus: seconds per metre |
| `ber` | probability | link model `error_rate` when `error_kind == BitErrorRate`, else 0 | |
| `propagation speed` | m/s | 299 792 458 (c) **[inferred default]** | used by distance-based delay |
| `channel count` | int | 1 | number of parallel channels |
| `packet formats` | list of names | empty = any | packets with other formats are rejected at the transmitter |
| `simplex` | bool | false | duplex links carry both directions |
| `bus` | string | "" | links of kind Bus with the same `bus` value form one bus with all endpoints as taps |

Statistic names for links carry the direction suffix ` -->` (a to b) and ` <--` (b to a) on
duplex links **[verified]**; simplex links have no suffix.

### 2.2 Transmitter / receiver channels
Point-to-point and bus channels **[verified]**: `data rate` (bits/s; the Ethernet point-to-point
ports leave it unspecified so that the link rate is used), `packet formats`. Receivers also have
`ecc threshold` (default 0.0 **[verified]**).

Radio transmitter channel **[verified from `wlan_station_adv`]**: `data rate` (1 Mbit/s there),
`packet formats`, `bandwidth` (kHz in OPNET; 22 000), `min frequency` (MHz; 2 402),
`spreading code` (disabled), `power` (W; 0.005), `modulation` (`dpsk`). Radio receiver channel:
`data rate`, `packet formats`, `bandwidth`, `min frequency`, `spreading code`,
`processing gain` (dB, 0), `modulation`, `noise figure` (1.0), `ecc threshold` (0.0).

Internally we use SI units everywhere: Hz for bandwidth and frequency, W for power, metres for
positions, m/s for speeds. `.nlm` attributes are read in SI units as well (documented in 5.2).

### 2.3 Node position and mobility
`x position`, `y position` (metres in our networks; OPNET uses subnet units), `altitude`
(metres, **[verified name/unit]**), optional `trajectory` = piecewise-linear list of
`(time, x, y, altitude)` waypoints: before the first waypoint the node is at its initial
position, between waypoints it moves linearly, after the last it stays there. Positions are
sampled at `start_tx` (and at `end_tx` for the radio `end_dist`).

## 3. Standard statistics **[names verified from the kernel string table and node models]**

Owner strings: links use the link name; transceiver channel statistics use
`<node>.<module>.channel [<i>]`. Collection kinds: `SumPerTime` (sum of samples divided by the
run length, the OPNET "sum/time" default for throughput), `TimeAverage` (piecewise constant
signal, time weighted), `Sample` (mean/min/max/std of the samples).

| Owner | Statistic | Kind | Meaning |
|---|---|---|---|
| ptp link | `point-to-point.throughput (bits/sec)` [` -->`/` <--`] | SumPerTime | bits delivered (accepted or not) per second |
| ptp link | `point-to-point.throughput (packets/sec)` [dir] | SumPerTime | packets completing reception per second |
| ptp link | `point-to-point.utilization` [dir] | TimeAverage | percent of time the channel is transmitting |
| ptp link | `point-to-point.queuing delay (sec)` [dir] | Sample | wait in the transmitter queue before transmission starts |
| ptp link | `low-level point-to-point.bit error rate` [dir] | Sample | errors / size per packet |
| ptp link | `low-level point-to-point.bit errors per packet` [dir] | Sample | |
| ptp link | `low-level point-to-point.packet loss ratio` [dir] | Sample | 1 when rejected by ecc, else 0 |
| ptp link | `low-level point-to-point.busy` [dir] | TimeAverage | 1 while a packet is being transmitted |
| bus | `bus.throughput (bits/sec)`, `bus.throughput (packets/sec)`, `bus.utilization`, `bus.queuing delay (sec)` | as above | |
| bus | `low-level bus.bit error rate`, `low-level bus.bit errors per packet`, `low-level bus.collision status`, `low-level bus.packet loss ratio` | Sample | collision status = 1 for a reception that collided |
| tx channel | `<kind> transmitter.busy` | TimeAverage | `<kind>` = `point-to-point`, `bus`, `radio` |
| tx channel | `<kind> transmitter.throughput (bits/sec)`, `... (packets/sec)` | SumPerTime | |
| tx channel | `<kind> transmitter.utilization` | TimeAverage | percent |
| tx channel | `<kind> transmitter.queue size (bits)`, `... (packets)` | TimeAverage | |
| tx channel | `<kind> transmitter.queuing delay (sec)` | Sample | |
| rx channel | `<kind> receiver.busy`, `throughput (bits/sec)`, `throughput (packets/sec)`, `utilization` | | |
| rx channel | `<kind> receiver.bit error rate`, `bit errors per packet`, `packet loss ratio` | Sample | |
| bus rx | `bus receiver.collision status` | Sample | |
| radio rx | `radio receiver.received power (W)`, `radio receiver.signal/noise ratio (dB)` | Sample | per accepted/evaluated packet |
| radio tx | `radio transmitter.# of receiver channels passing closure stage`, `% of receiver channels passing closure stage`, `# of receiver channels marked "valid" by channel match stage`, `% ... "valid" ...`, `# ... "noise" ...`, `% ... "noise" ...`, `# ... "ignore" ...`, `% ... "ignore" ...` | Sample | per transmission |

Only the statistics requested through `StatRegistry::enable_vectors()` keep their sample
series; all keep summaries. Results are written after the run (`Network::write_results`)
through `results::RunWriter` (scalars: mean/sum-per-time/time-average; vectors: all samples).
Statistics are written by exactly one node each (the node that owns the channel; link
statistics for direction a->b belong to b's receiver), so partitions never share a statistic.

## 4. Nodes, modules, streams, statwires

* A node is a set of modules: processors/queues (user logic through `ProcessBehaviour`:
  `begin`, `on_packet(stream, Packet)`, `on_self(code, arg)`, `on_statwire(wire, value)`,
  `end`) and transmitters/receivers (implemented here). A processor sends on output stream `i`
  with `ModuleContext::send(i, pkt)`; streams deliver at the same simulation time as a new event.
* Transmitter input stream `i` feeds channel `i`; receiver channel `i` feeds output stream `i`.
  Each channel serialises transmissions (FIFO queue, one packet on the medium at a time);
  channels of one transmitter are independent.
* Statwires: a module writes a named local statistic (`ModuleContext::stat_write`); every
  statwire from that statistic delivers the value to the destination module (`on_statwire`) as
  an event at the same time. Transceivers publish `busy` (tx and rx) and, for bus / radio
  receivers, `collision status`, so a MAC can be wired like OPNET's Ethernet models.
* Each node is one kernel module. Intra-node events use `schedule_self`; link deliveries use
  `Context::send(rx node, prop_delay)`. The kernel link lookahead is the smallest propagation
  delay of the link, so cross-partition delivery is always legal.

## 5. Instantiation from a `.nlm` model and partitioning

### 5.1 Partitioner
Union-find groups: zero-delay point-to-point links, all taps of a bus, and all radio nodes
(their propagation delay varies with mobility and the receiver group is global) are forced into
one group. Remaining groups are merged Kruskal-style by increasing link delay until the number of
groups equals the requested partition count (ties broken by node index), so the smallest
cross-partition lookahead is as large as possible. Groups are numbered in order of their lowest
node index. The result depends only on the model, never on thread count.

### 5.2 Model conventions
* Module kinds `Transmitter`/`Receiver` carry module attrs: `transceiver` enum
  `ptp`/`bus`/`radio` (default: kind of the link attached, else `ptp`), `channel count`, and per
  channel `data rate`, `packet formats` (list of strings or comma string), `bandwidth`,
  `min frequency`, `spreading code`, `power`, `modulation`, `processing gain`, `noise figure`,
  `ecc threshold` (scalar = all channels, or list = per channel).
* Promotion: a node-model attribute named `<module>.<attr>` overrides the module attr; node
  instance attrs and scenario overrides apply on top (only promoted attributes, enforced by the
  model validator). Node attributes `altitude` (Double) and `trajectory` (List of Compound
  `time`, `x`, `y`, `altitude`) are read when present.
* Link attributes as in 2.1; `delay` may be a Double (seconds) or the enum/string
  `Distance Based`.
* Process models are created by name through a `ProcessFactory` supplied by the caller
  (the process-model module is separate); modules whose process model has no factory get an
  inert behaviour when `InstantiateOptions::allow_missing_processes` is set.

## 6. Determinism
* Per-node `PacketIdGenerator` stream = node index, per-node `Rng(seed, node_index)` and per
  receiver channel `Rng(seed, 1<<32 | channel key)`: identical for any partitioning.
* All ordered containers are vectors indexed by dense ids or `std::map`; no unordered iteration.
* Delay arithmetic: `tx_delay` in ps uses exact 128-bit integer `size * 1e12 / rate` with
  round-half-up when the rate is an integer number of bits per second; otherwise
  `llround(size / rate * 1e12)`. Distance-based delays go through `SimTime::from_seconds`.

## 7. Tests (`netlab_netmodel_tests`)
ptp transfer time equals txdel + propdel in ps; BER error stage error count within
4 standard deviations of `n*p` plus exact edge cases; bus collision on a two-station bus;
radio two-node link budget equal to Friis; channel occupancy serialisation; identical traces
for a 16-node chain with 1 vs 4 partitions / threads; `.nlm` instantiation round trip;
registered statistic names match the table above.

## 8. Known limitations / deviations
* Radio `closure` default is planar range based; OPNET's default uses Earth-curvature
  line of sight with geodetic coordinates. Antenna patterns are not modelled (0 dB gains).
* Background-utilisation ("bgutil") stage variants and link failure/recovery are not modelled.
* OPNET samples bit errors by inverting the binomial CMF with one uniform draw; we use the
  rng module's binomial sampler (same distribution, different draw sequence).
