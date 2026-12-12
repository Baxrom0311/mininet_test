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

Study sources used for this document (read only, nothing copied): the standard model library
extracted on the server (node models `wlan_station_adv`, `ethernet_wkstn_adv`, the pipeline
support header and the distance-based link-delay helper in `links/`), and the default bus
pipeline-stage sources read from the Windows installation (txdel, closure, propdel, coll,
error, ecc). The point-to-point stages use the same algorithms without the closure and
collision steps. The Windows VM was not reachable during the final implementation session, so
the radio stage *behaviour* remains **[inferred]** while the radio attribute and stage *order*
is **[verified]** from the node models.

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
| 8 | `bkgnoise` | rx | `noise figure * k_B * 290 K * rx bandwidth + 1e-26 W/Hz * rx bandwidth`, i.e. receiver noise `(NF - 1) T0` plus the background at `T0` (the thermal floor `k T0 B` is present for an ideal receiver, NF = 1) plus ambient noise **[verified: constants k_B = 1.379e-23, T0 = 290, ambient 1e-26 in the std headers; the `(NF-1) T0 + T0` form in the std library's generic bkgnoise helper]** | `bkg_noise_w` |
| 9 | `inoise` | rx, on every arrival/departure at the channel | sum of received power of the other packets currently arriving on the same rx channel (valid and noise ones) | `noise_accum_w` |
| 10 | `snr` | rx, per segment | `10 log10(P_rx / (bkg + inoise))` | `snr_db` |
| 11 | `ber` | rx, per segment | modulation curve lookup at `snr_db + processing gain`; the receiver's `modulation` must name a curve of the network's `ModulationTable` (checked by `attach()`, `Errc::InvalidArgument`), default `bpsk` **[verified: the kernel's built-in default]** | `ber` |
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
| `delay` | seconds | link model `delay`; *distance based* when the link attribute `distance based` is true, when `delay` is the string `Distance Based`, or when the numeric delay is the sentinel `1e15` s **[verified: pipeline support header]** | bus: seconds per metre |
| `ber` | probability | link model `error_rate` when `error_kind == BitErrorRate`, else 0 | |
| `propagation speed` | m/s | 299 792 458 (c) **[inferred default]** | used by distance-based delay; the OPNET link models spell the attribute `Propagation Speed` **[verified]**, which `instantiate()` accepts as well |
| `channel count` | int | 1 | number of parallel channels |
| `packet formats` | list of names | empty = any | packets with other formats are rejected at the transmitter |
| `simplex` | bool | false | duplex links carry both directions |
| `bus` | string | "" | links of kind Bus with the same `bus` value form one bus with all endpoints as taps |

Statistic names for links carry the direction suffix ` -->` (a to b) and ` <--` (b to a) on
duplex links for `throughput`, `utilization`, `queuing delay` and `low-level ... busy`
**[verified]**; the low-level reception statistics (`bit error rate`, `bit errors per packet`,
`packet loss ratio`) exist once per link without a suffix **[verified: kernel string table]**.
Simplex links have no suffix.

### 2.2 Transmitter / receiver channels
Point-to-point and bus channels **[verified]**: `data rate` (bits/s; the Ethernet point-to-point
ports leave it unspecified so that the link rate is used), `packet formats`. Receiver *modules*
also have `ecc threshold` (default 0.0 **[verified]**), one value for all channels.

Radio transmitter channel **[verified from `wlan_station_adv`]**: `data rate` (1 Mbit/s there),
`packet formats`, `bandwidth` (kHz in OPNET; 22 000), `min frequency` (MHz; 2 402),
`spreading code` (disabled), `power` (W; 0.005), `modulation` (`dpsk`; the kernel default is
`bpsk` **[verified]**). Radio receiver channel: `data rate`, `packet formats`, `bandwidth`,
`min frequency`, `spreading code`, `processing gain` (dB, 0), `modulation` (default `bpsk`).
Radio receiver *module* **[verified: kernel object attribute lists]**: `noise figure` (1.0, a
linear ratio >= 1) and `ecc threshold` (0.0) belong to the module, not to the channel; our
`RxChannelAttrs` carries copies per channel, `instantiate()` reads them as scalars and rejects
per-channel lists. That `noise figure` is a linear ratio (not dB) is **[inferred]** from the
kernel default 1.0: the only readable reference implementation of the noise formula is a
protocol-library helper that takes its own noise figure in dB and converts it first.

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
| ptp link | `point-to-point.queuing delay (sec)` [dir] | Sample | one sample per transmitted packet, written at the instant its LAST BIT leaves: the wait in the transmitter queue **plus that packet's own transmission time** (issue N-V2) |
| ptp link | `low-level point-to-point.bit error rate` (no suffix) | Sample | errors / size per packet, both directions of a duplex link |
| ptp link | `low-level point-to-point.bit errors per packet` (no suffix) | Sample | |
| ptp link | `low-level point-to-point.packet loss ratio` (no suffix) | Sample | 1 when rejected by ecc, else 0 |
| ptp link | `low-level point-to-point.busy` [dir] | TimeAverage | 1 while a packet is being transmitted |
| bus | `bus.throughput (bits/sec)`, `bus.throughput (packets/sec)`, `bus.utilization`, `bus.queuing delay (sec)` | as above | |
| bus | `low-level bus.bit error rate`, `low-level bus.bit errors per packet`, `low-level bus.collision status`, `low-level bus.packet loss ratio` | Sample | collision status = 1 for a reception that collided |
| tx channel | `<kind> transmitter.busy` | TimeAverage | `<kind>` = `point-to-point`, `bus`, `radio` |
| tx channel | `<kind> transmitter.throughput (bits/sec)`, `... (packets/sec)` | SumPerTime | |
| tx channel | `<kind> transmitter.utilization` | TimeAverage | percent |
| tx channel | `<kind> transmitter.queue size (bits)`, `... (packets)` | TimeAverage | |
| tx channel | `<kind> transmitter.queuing delay (sec)` | Sample | same definition and same write instant as the link's above |
| rx channel | `<kind> receiver.busy`, `throughput (bits/sec)`, `throughput (packets/sec)`, `utilization` | | throughput = successfully received (accepted) packets/bits **[verified: kernel statistic description]** |
| rx channel | `<kind> receiver.bit error rate`, `bit errors per packet`, `packet loss ratio` | Sample | |
| bus rx | `bus receiver.collision status` | Sample | |
| radio rx | `radio receiver.received power (W)`, `radio receiver.signal/noise ratio (dB)` | Sample | per accepted/evaluated packet |
| radio tx | `radio transmitter.# of receiver channels passing closure stage`, `% of receiver channels passing closure stage`, `# of receiver channels marked "valid" by channel match stage`, `% ... "valid" ...`, `# ... "noise" ...`, `% ... "noise" ...`, `# ... "ignore" ...`, `% ... "ignore" ...` | Sample | per transmission; `% passing closure` is relative to the receiver group, the three channel-match percentages are relative to the channels that passed closure (only those reach `chanmatch`; nothing is recorded when none passes) **[verified: kernel statistic descriptions]** |

Only the statistics requested through `StatRegistry::enable_vectors()` /
`Network::request_vectors()` keep their sample series; all keep summaries. Results are written
after the run (`Network::write_results`) through `results::RunWriter` (Sample statistics as a
summary record, sum-per-time and time-average statistics as one scalar; vectors: all samples).
A statistic with no sample is not written. Time-average statistics start at 0 at run start
(`Statistic::start`), so a link that is idle for the first second has utilization 0 over it.

Who records what (each `Statistic` object is written by exactly one node, so partitions
never share one; `add_node` therefore refuses duplicate node names and `attach()` refuses two
modules whose owner strings collide, e.g. node `N` module `a.b` vs node `N.a` module `b`, with
`Errc::Duplicate`):
* Transmitter side (the node owning the tx channel), for the tx channel **and** the link
  direction: `busy`/`utilization` go to 1/100 at `start_tx` and back to 0 at `end_tx`
  (if nothing is queued), `queuing delay` is sampled at `tx_end`
  (`tx_end - enqueue time`, i.e. the wait plus this packet's own transmission time - issue N-V2),
  `throughput` is written as a held level from `start_tx` and returned to zero at `tx_end` when
  the transmitter goes idle (issue N-V1), queue sizes change on enqueue / dequeue. A transmission
  still in flight when the run ends therefore contributes no `queuing delay` sample at all (and
  raises `throughput` without ever lowering it again), which is what the reference does too - a
  measured oddity of its own export is recorded in issue N-V2 below.
* Receiver side (the node owning the rx channel), for the rx channel **and** the link
  direction: `low-level ... bit error rate`, `bit errors per packet`, `packet loss ratio`,
  `collision status` are sampled at `end_rx` for every reception that completes (radio: every
  *valid* reception; noise receptions are not counted), rx `throughput` counts *accepted*
  receptions only, rx `busy`/`utilization` are 1/100 while at least one reception is in progress,
  radio `received power (W)` is sampled at `start_rx` and `signal/noise ratio (dB)` once per
  segment.
* Bus link statistics are written by all taps, which the partitioner keeps in one partition.
* The unsuffixed low-level statistics of a *duplex* link are fed by two internal per-direction
  statistics (one writer each); `run()` merges them into the published one in a fixed order
  (a->b then b->a, series merged by time), so the result is independent of the partitioning.

## 4. Nodes, modules, streams, statwires

* A node is a set of modules: processors/queues (user logic through `ProcessBehaviour`:
  `begin`, `on_packet(stream, Packet)`, `on_self(code, arg)`, `on_statwire(wire, value)`,
  `end`) and transmitters/receivers (implemented here). A processor sends on output stream `i`
  with `ModuleContext::send(i, pkt)`; streams deliver at the same simulation time as a new event.
* Transmitter input stream `i` feeds channel `i`; receiver channel `i` feeds output stream `i`.
  Each channel serialises transmissions (FIFO queue, one packet on the medium at a time);
  channels of one transmitter are independent.
* Statwires: a module writes a named local statistic (`ModuleContext::stat_write`); every
  statwire from that statistic delivers the value to the destination processor
  (`on_statwire(wire, value)`) as an event at the same time. `wire` is `StatWireSpec::dst_index`
  (OPNET's `instat [k]`), or, when left at `kAutoWireIndex`, the number of wires already
  entering that processor. Transceivers publish per channel, named like OPNET's wire sources
  (`channel [<i>] <stat>`): `channel [i] <kind> transmitter.busy` (1 at `start_tx`, 0 at
  `end_tx`), `channel [i] <kind> receiver.busy`, `channel [i] bus receiver.collision status`
  (1 when a collision is detected, 0 when the channel falls idle) and
  `channel [i] radio receiver.received power (W)`, so a MAC can be wired like OPNET's Ethernet
  models. A processor's own `stat_write` also feeds the `Statistic` of that name registered in
  `setup()`. The statwire fan-out of the transceiver-published statistics is resolved once in
  `attach()` (per channel: the wire indices fed by its `busy`, `collision status` and
  `received power (W)`), so the transmit/receive hot path builds no strings and searches no maps.
* A packet handed to a transmitter channel that is not connected to any link is dropped: it is
  counted in `TxChannelInfo::packets_dropped` and traced as `tx drop (unconnected)` (OPNET node
  models routinely carry unconnected ports, so this is not an attach error).
* Each node is one kernel module. Intra-node events use `schedule_self`; link deliveries use
  `Context::send(rx node, prop_delay)`. The kernel keeps one lookahead per directed node pair, so
  `attach()` declares, for every pair of nodes in different partitions, the *smallest* constraint
  delay among all links joining them (parallel links of different delays are common), and
  cross-partition delivery is always legal.
* Pipelines (`set_ptp_pipeline`, `set_bus_pipeline`, `set_radio_pipeline`,
  `set_module_radio_pipeline`) are installed before `attach()`; afterwards they are refused
  (`Errc::InvalidArgument`) because the partition constraints and radio receiver groups were
  derived from them. Every stage must be set (an empty `std::function` would throw out of a
  kernel handler); only `rxgroup` may be left empty (= every radio receiver channel).
* Errors hit inside handlers (e.g. a kernel send refusal) are recorded per node, and `run()`
  returns the error of the lowest node index, so the diagnostic does not depend on thread timing.
* Index-taking lookups (`node_name`, `module_type`, `tx_channel`, ...) have the precondition that
  the index is valid (asserted in debug builds); they never throw. Names are resolved with
  `find_node` / `find_module` / `find_link`, which return `std::nullopt`; node and link names are
  kept in an index, so those lookups and the duplicate-name checks of `add_node` / `add_ptp_link` /
  `add_bus` are O(log n) rather than a scan (`find_module` scans one node's modules).
* `run()` is one-shot: it posts the begin interrupts and folds the per-direction low-level link
  statistics into the published ones, so a second call is refused with `Errc::InvalidArgument`.

## 5. Instantiation from a `.nlm` model and partitioning

### 5.1 Partitioner
Union-find groups: zero-delay point-to-point links, all taps of a bus, and all radio nodes
(their propagation delay varies with mobility and the receiver group is global) are forced into
one group. Remaining groups are merged Kruskal-style by increasing link delay until the number of
groups equals the requested partition count (ties broken by node index), so the smallest
cross-partition lookahead is as large as possible. Groups are numbered in order of their lowest
node index. The result depends only on the model, never on thread count.

When partitioning pays off: the kernel runs YAWNS windows of length `Lmin` (the smallest
cross-partition lookahead) separated by barriers, so the expected number of events per window,
`event rate x Lmin`, must be large compared with the thread count for a speed-up. Link delays of
tens of microseconds on a small topology give windows of a handful of events and a partitioned
run is then many times *slower* than the sequential one (measured: 10-14x on a 28-node mixed
topology). Use `min_cross_lookahead()` to check an assignment, or fewer partitions. This is also
why radio nodes are kept in one partition: a positive radio lookahead would be `distance / c`
(1 us per 300 m), and every (transmitter node, receiver node) pair would need its own kernel
link, which is O(R^2) declarations for R radio nodes; both make a split radio cluster slower
than a sequential one in practically every scenario.

### 5.2 Model conventions (`instantiate()`)
* Nodes are created in model order; `x`/`y` are metres, `altitude` (Double, metres) and
  `trajectory` (List of Compound `time` s, `x`, `y`, `altitude`) are read as node attributes
  when the node model declares them.
* Attribute lookup: node `scenario override > node instance value > node-model default`;
  link `override > link instance value > link-model default`; module attribute `a` of module
  `m`: the node-level attribute named `m.a` (promotion: its effective node value, **including the
  node-model default**, wins) else the module's own attribute. The model validator only lets
  promoted attributes be overridden, so promotion is explicit in the node model.
* Transmitter / receiver modules: `transceiver` (`ptp`/`point-to-point`, `bus`, `radio`) else
  the kind of the link naming the module in `a_module`/`b_module`, else the common kind of all
  links touching the node, else ptp; `channel count` (Int, default 1); per channel
  `data rate` (bit/s), `packet formats` (list of strings or comma-separated string),
  `bandwidth` (Hz), `min frequency` (Hz), `spreading code` (Int; anything else = none),
  `power` (W), `modulation` (curve name, default `bpsk`), `processing gain` (dB). A scalar
  applies to every channel; a list of numbers gives one value per channel (the last repeats).
  `channel count` must be a positive integer (an Int, or a Double with an integral value), else
  `Errc::Model`. `noise figure` and `ecc threshold` are receiver-*module* scalars applied to all
  channels; a list is rejected with `Errc::Model`.
* Process modules (`Processor`, `Queue`, `Generator`, `Sink`, `Other`) are created through the
  `ProcessRegistry`: key = process model name, or the module kind name (`"Generator"`, `"Sink"`,
  `"Queue"`, `"Processor"`, `"Other"`) when the module has no process model. The factory gets a
  `ProcessSpec` with the effective module attributes (module attrs plus the process model's
  declared attributes). Missing factory: error, or an inert behaviour when
  `InstantiateOptions::allow_missing_processes` is set.
* Connections: `Stream` -> `add_stream` (indices as given); `StatWire` -> `add_statwire` with an
  automatic wire index (the `.nlm` validator fixes statwire indices to 0).
* Links: `data rate` (else link model `rate_bps`; 0 = channels decide), `delay` (Double seconds,
  the string/enum `Distance Based`, or the numeric sentinel `>= 1e15` = distance based; for a bus
  the value is seconds per metre; else link model `delay`; a delay that does not fit the int64
  picosecond clock, i.e. above 9.2e6 s, or that is negative/non-finite, is `Errc::Model`),
  `distance based` (Bool), `ber` (else link model error rate when its error kind is
  BitErrorRate), `Propagation Speed` / `propagation speed` / `propagation_speed` (m/s), `packet formats`, `simplex`
  (Bool). Endpoint modules: the module named in `a_module`/`b_module` plus, when needed, the
  first unconnected transceiver of the other type and the same kind on that node; unnamed
  endpoints take the first unconnected transmitter/receiver of the link kind.
* Bus links: every model link whose link model is `Bus` adds its two endpoints as taps of the
  bus named by the link attribute `bus` (default: the link name); several model links with
  the same `bus` form one bus (the first link's attributes win). Radio links need no link
  object: the transceivers are simply radio.
* Scenario statistics: every enabled `StatSelection` whose mode is not `Disabled` requests the
  sample series of `(scope, name)`, where `scope` is `*`, a link name, a node name (matches all
  its modules/channels) or a full owner string.
* `Instance` carries the network, the effective seed (`InstantiateOptions::seed` > scenario
  seed > 0), the scenario duration and name. The `Model` must outlive the instance when
  `ProcessSpec::definition` pointers are kept.

## 6. Determinism
* Per-node `PacketIdGenerator` stream = node index, per-node `Rng(seed, node_index)` and per
  receiver channel `Rng(seed, 1<<32 | channel key)`: identical for any partitioning.
* All ordered containers are vectors indexed by dense ids or `std::map`; no unordered iteration.
* Delay arithmetic: `tx_delay` in ps uses exact 128-bit integer `size * 1e12 / rate` with
  round-half-up when the rate is an integer number of bits per second; otherwise
  `llround(size / rate * 1e12)`. Distance-based delays go through `SimTime::from_seconds`.
* Partition constraints (`Network::partition_constraints`): a point-to-point link contributes
  its fixed `delay`, or `distance / propagation speed` when distance based and both ends are
  static; it contributes 0 (ends must share a partition) when an end has a trajectory or the
  link has a custom pipeline (whose propdel may return anything). Bus taps and all radio nodes
  are chained with 0. `attach()` refuses an assignment that splits a 0 constraint and declares
  the kernel links with the smallest constraint delay of each node pair, which the default
  propdel stage reproduces bit for bit, so a cross-partition `Context::send(prop_delay)` is
  always legal.
* Radio interference: the per-reception `noise_accum_w` is `total - own` over the active
  receptions of the channel (total summed in active-vector order, O(k) per arrival/departure).
* Radio segments: the bits of a reception that have arrived by `now` are
  `size * (now - start_rx) / (end_rx - start_rx)` in 128-bit integer arithmetic; the error stage
  runs over the difference to the previous segment boundary.

## 7. Tests (`netlab_netmodel_tests`)
* `transmission_delay` exactness (1/3 s = 333 333 333 333 ps, T1 frame times), bit-error
  sampling edge cases and means, modulation curves (BPSK at 10 dB = 3.87e-6, clamping,
  log-linear interpolation), band overlap, Friis and noise helpers, trajectories, default
  stage behaviour (ptp, bus coll/ecc, radio chanmatch/power).
* Partitioner: zero-delay groups, Kruskal order, numbering, order independence.
* ptp: arrival time = txdel + propdel exactly in ps (T1 rate, odd packet sizes), queueing /
  occupancy of a channel (3 packets, utilization 24 %), BER statistics (200 x 10 000 bits at
  1e-3: error count within 4 sigma of 2000 -- a false failure has probability ~6e-5 and the
  seed is fixed), ecc threshold 0 vs 1, independent channels, format rejection, statwires
  (busy 1/0 with explicit and automatic wire indices), topology validation errors.
* Bus: simultaneous transmissions collide at every tap (including the sender's own receiver),
  a later lone transmission is accepted at exactly `1 ms + 200 m * 5 ns/m`, back-to-back
  packets do not collide, collision statwire, co-location constraint.
* Radio: two-node received power equals Friis to 1e-12 relative, SNR equals
  `10 log10(P / (k T0 B + 1e-26 B))` (~21 dB for 0.1 W over 1 km at 2.4 GHz, 20 MHz),
  arrival at `start + 8 ms + d/c`, closure/chanmatch counters and percentages (denominators:
  group size vs channels passing closure); low-SNR BER through the BPSK curve with a noise
  figure derived from the corrected formula (errors within 5 sigma of `n * BER(4 dB)`); an
  interferer of equal received power pulls the segment SINR to just below 0 dB (> 20 dB below the
  clean ~27 dB); closure range, band mismatch (`Ignore`) and a moving node leaving the range;
  unknown modulation refused at attach, custom curve accepted; receiver throughput counts only
  accepted packets; the radio receiver statwires (`received power (W)`, `busy`) deliver the
  expected Friis power and the busy/idle transitions.
* Modulation curves: the seven standard curves are checked against committed reference BER values
  (relative 1e-12), so a formula change or a grossly different libm fails instead of silently
  shifting every radio result.
* Determinism: a 16-node duplex chain with random packet sizes and BER 1e-5 produces the same
  merged trace (time, node, text, packet id), the same event count and bit-identical
  statistics for 1, 4, 8 and 16 partitions on 1 to 8 threads. Partition constraints: mobile
  ends and the radio chain give 0, static distance-based links give `d / speed`; four static radio
  nodes share one partition, a hand-made split is refused, and the 3-partition/3-thread run
  reproduces the sequential trace.
* Parallel links of different delays between one node pair across partitions: the kernel
  lookahead is the smaller delay and all packets arrive. Duplicate node names, duplicate link
  names, empty stages, wrong-kind links, setters after attach, statistic owner collisions, a
  second `run()` and unconnected transmitters (drop counter + trace) are covered.
* Instantiation: `.nlm` write/load, attribute lookup and promotion rules, scenario overrides,
  trajectory and altitude, channel attributes, vector selection, run with 2 partitions;
  options and errors; bus and radio kinds from link model / `transceiver` attribute; `channel
  count` validation (1e300, 0, 1.5, strings rejected; 2.0 accepted); the 1e15 delay sentinel,
  out-of-range delays and `Propagation Speed`; receiver-module scalars and the `bpsk` default.
* Statistic names registered for a ptp duplex link, a 2-channel bus tap and a radio
  transceiver equal the table in §3 exactly; statistic kinds, vectors and results writing
  through `results::RunWriter` / `RunReader`; duplex low-level statistics merge both directions
  bit-identically for 1 and 2 partitions; a 2000-host chain (~90k statistics) attaches in
  well under the quadratic-registration time.

## 8. What the point-to-point validation capture measured (2026-12-10)

The validation case `ptp-link-throughput-delay` was compared against a real capture of the
reference simulator on 2026-12-10 (one duplex point-to-point link at 1 Mbit/s with a 2 ms delay,
one 1000-bit packet every 10 ms, ten seeds, a 90 s window; see
`sim/validation/cases/ptp-link-throughput-delay.md`). Seven numbers agree. Two differences in the
*shape* of a link statistic came out of it, and both are ours. Neither is reachable by the
reductions the case compares, and both are recorded here rather than fixed, which is also how the
same family of difference was handled on the Ethernet side (issues E-V5, E-V7 and E-V8 in
`sim/docs/ethernet.md`).

### Issue N-V1 (FIXED 2026-12-11, was OURS): a link direction's `throughput` was one impulse at the END of a transmission; theirs is a held level that starts at the BEGINNING

MEASURED, both sides over the same 100.005 s run of the same operating point:

| | reference | ours |
|---|---|---|
| rows in the series | 20002 | 10000 |
| at `t = 0` | one sample, value 0 | nothing |
| per packet | `1000` at `k*10 ms`, then `0` at `k*10 ms + 1 ms` | `1000` at `k*10 ms + 1 ms` |
| last row | a terminator at `t = duration` | nothing |
| in-window `count` | 18000 | 9000 |
| in-window `mean` | 500 | 1000 |
| in-window `sum` | 9e6 | 9e6 |
| in-window `sum/time` | 100000 | 100000 |

(That is the measurement **as the issue was opened**, and two of its rows have since moved: the
paired write landed with the fix below, and the `at t = 0` row landed on 2026-12-12 with the rule in
section 22 of `sim/docs/validation.md`. The `last row` row has not moved and will not: the
terminator is a property of their converter. The comparison table under "What the fix is worth"
carries the current numbers.)

So the two sides disagree about *when* a transmission is counted (they count it as it starts, we
count it as it finishes) and about whether the counter is returned to zero afterwards. Three
consequences, in order of how much they matter:

1. a measurement window whose edge falls inside a transmission attributes that packet to a
   different window on the two sides. This case is built so that cannot happen - the window edges
   are 2 ms clear of every write instant (`sim/docs/validation.md` section 8, step 4) - but a case
   that is not built that way would see a one-packet difference and have no way to tell it from a
   model difference;
2. `count`, `mean` and `time-average` of the series are not comparable at all between the two
   sides. `sum` and `sum/time` are, exactly, which is why those are what the case compares;
3. the same link's `utilization` already has the reference's shape in our code - 100 at the
   transmission start and 0 at its end, written in `tx_begin`/`tx_end` - so the inconsistency is
   internal: `Network::Impl::tx_begin` records `util` and `busy` and `Network::Impl::tx_end`
   records `thr_bits` and `thr_pkts`.

**Fixed on 2026-12-11.** `thr_bits` and `thr_pkts` are now written in `start_tx`, at the first
bit, and returned to zero in `tx_end` when the transmitter goes idle - the same shape as the
`util` and `busy` writes beside them, which already had it. The fix was deliberately NOT made on
the branch that found it: the write instant of a statistic is observable behaviour, and this
project does not adjust a model while a comparison against it is being written.

What the fix is worth, measured the same day on the same seed (1415) of the same case:

| | before | after | reference |
|---|---|---|---|
| samples in the series | 10000 | **20000** | 20000 |
| rows in the series file | 10000 | **20001** (since 2026-12-12) | 20002 (`Number of values`) |
| shape | `1000` at `k*10 ms + 1 ms` | `1000` at `k*10 ms`, `0` at `k*10 ms + 1 ms` | the same |
| in-window `count`, `mean` | not comparable | comparable | 18000, 500 |
| `sum`, `sum/time` | identical | identical | identical |

(The reference's 20002 declared elements are its 20000 samples, the opening row at `t = 0` and the
`Vector end` terminator; the opening row is ours since 2026-12-12 and the terminator never will be,
because it belongs to their converter rather than to a statistic. See section 22 of
`sim/docs/validation.md`.)

`ptp-link-throughput-delay` still reads 7 pass, 0 fail, which is the expected result and not a
weak one: the case compares `sum` and `sum-per-time` precisely BECAUSE those two were invariant
under this defect, so a fix that changed them would have been a fix that broke something.

**The two rows that were still missing, and they are not this issue - ONE OF THEM FIXED
2026-12-12, the other never will be.** 20000 against the reference's 20002 was written up here as
two missing rows, "one sample at `t = 0` with value 0, and one terminator row at `t = duration`".
Measured 2026-12-12 (`sim/docs/validation.md` section 21, which is the rule this was waiting for):
it is **one** row, not two. The terminator is the converter's own end-of-vector marker and is not a
sample at all, so our writer was short of exactly the vector's *opening* row:

> every vector of a statistic attached to an OBJECT - a module's local statistic, or a link
> channel's kernel statistic - opens with exactly one row at `t = 0`, carrying the statistic's
> value then or the word `Undefined` when it has none; a GLOBAL statistic's vector has no opening
> row.

**How the rule was corrected, and it is the part worth keeping:** the first draft put the value axis
on who OWNS the statistic - kernel versus model - and the capture falsified it. On one idle channel
in one run, `throughput` and `utilization` open with the number **0** while `queuing delay (sec)`
opens `Undefined`. An idle link has a defined throughput and a defined utilization; it has no
queuing delay. So the axis is not ownership, it is whether the quantity HAS a value with nothing
having happened - and the prediction that said "kernel statistic, therefore 0" was wrong about
exactly that statistic.

The opening row is now written (`sim/docs/validation.md` section 22). In this module it lands as
`kernel_series_bounds`: a link's or channel's level (`TimeAverage`) and rate (`SumPerTime`) open
with **0**, and a per-observation value (`Sample`: queuing delay, bit error rate, bit errors per
packet, packet loss ratio, collision status, received power, signal/noise ratio) opens with **no
value**. A behaviour's own local statistic, written by a model rather than maintained by the kernel,
opens with no value whatever its kind, because a model statistic has none until the model writes
one. The rule sits on `StatRegistry::add`, so a statistic added later gets the opening row without
its author having to know about any of this.

**20001 of their 20002 rows are therefore ours**, and the last one is a property of the reference's
converter rather than of a statistic. Every comparison this project makes still uses a half-open
window that excludes `t = 0`, so nothing compared moved - which was checked by running the whole
harness before and after, not argued.

### Issue N-V2 (CLOSED 2026-12-12, was OURS): `point-to-point.queuing delay (sec)` is the wait plus the transmitted packet's own transmission time, written at its last bit

**The decision: we adopt the reference's definition.** `queuing delay (sec)` is now, on the link
direction and on the transmitter channel alike, one sample per transmitted packet, worth

    (the instant that packet's LAST bit leaves the transmitter) - (the instant it reached the transmitter)

and written at that last-bit instant. That is the wait in the queue **plus that packet's own
transmission time**. It used to be the wait alone, sampled when transmission *began*.

#### What was measured, and in what order

The issue was opened on 2026-12-10 by the `ptp-link-throughput-delay` capture, at an operating
point whose queue is never occupied: the reference's samples were all 1 ms - exactly the
transmission time of a 1000-bit packet at 1 Mbit/s - and ours were all 0. That identified a
candidate but could not settle it, because with an empty queue and a fixed packet size "wait +
this packet's transmission time" and "wait + the previous packet's transmission time" are the
same number.

A **loaded** operating point was then built for the purpose and measured on 2026-12-11/12
(scenario `NLQ8-load`, generated from this case's own scenario program so the two cannot drift
apart: 1 Mbit/s duplex link, 2 ms propagation, packet size `uniform_int (400,1600)` bits,
`exponential (0.00125)` arrivals, rho = 0.8, seeds 1415 and 9265, 20.005 s). A random packet size
is what makes the question answerable: "this packet's transmission time" and "the one ahead of
it" are then different numbers. Over all **30 406** transmitted packets of the two runs, the
deviation of the reference's sample from each candidate:

| candidate | worst deviation over 30 406 packets |
|---|---|
| wait + **this** packet's transmission time | **1.8e-15 s** |
| wait + the PREVIOUS packet's transmission time | 1.24e-3 s |
| wait alone (what we used to write) | 1.60e-3 s |

and the write instant: `max |write instant - that packet's transmission end| = 0 s, exactly`.
Equivalently, their end-to-end delay minus their queuing delay is the link's propagation delay on
every packet to 1.1e-15 s. Their realised numbers at that point, seed 1415: n = 15089, mean
0.003087137 s, **min 0.000400000** (= 400 bits / 1 Mbit/s, the smallest packet's own transmission
time with zero wait - a lower bound that only this definition explains), max 0.016496695;
utilisation 0.7913, 1.66 packets waiting on average, peak 16.

#### Why we adopt it rather than keep ours

This project is a 1:1 rebuild, so the reference's definition is the default answer and the burden
is on keeping ours. Nothing argues for keeping ours:

* the quantity we wrote is still available and is not lost by the change. The wait alone is
  `queuing delay - size / data rate`, and both terms are statistics the model already publishes;
  the reverse direction is not true, because recovering the service term from the wait needs the
  size of the packet the sample belongs to, which the series does not carry.
* the difference was NOT a constant offset that a reader could correct for. Measured at the loaded
  point: 0.000997 s on average and between 0.0004 s and 0.0016 s per packet.
* nothing in this tree read the statistic. Searched, not assumed - see the next subsection.

#### Where the sample is written, before and after

`Network::Impl::start_tx` wrote `rec(t.st.qdelay, now, (now - enqueued).seconds())`, at the first
bit. It no longer writes the statistic at all; it stores `enqueued` on the transmitter channel
(`TxChannel::cur_enqueued`), and `Network::Impl::tx_end` - which the kernel runs at exactly
`start_tx + tx_delay`, the last bit - writes `now - cur_enqueued` to the channel's statistic and
the link direction's. The write sits **before** `tx_end`'s dequeue branch, which tail-calls
`start_tx` and returns: after it, every packet followed by a queued one would have been skipped,
which is every packet whose wait is non-zero. `now - cur_enqueued` is a difference of two int64
picosecond instants, so the service term is exact rather than a sum of two rounded doubles.

Three consequences worth stating because no test would have failed on them:

1. a transmission still in flight when the run ends now contributes **no sample**, where before it
   contributed one at its start. The reference does the same - it writes the sample at the last
   bit, so a packet whose last bit never leaves has none - and the previous measurement of
   `NLQ8-load` seed 1415 caught the matching oddity on their side from the other direction: a
   transmission in flight at the end leaves their `utilization` series with an unpaired `100` and
   their `throughput` series with no row for that packet at all. Both instants are outside every
   window this project compares over.
2. the value is larger than it was by one service time, so a *threshold* on this statistic (there
   is none in this tree) would have moved.
3. bus and radio transmitters got the change too, because there is one transmitter queue in this
   module and one `tx_end`. Only the point-to-point case is measured against the reference; the
   definition is applied to the other two kinds because they are the same queue and the same code,
   and that is recorded here rather than claimed as a measurement.

#### What depended on the old definition: nothing, and here is the search

* `grep -rn "queuing delay"` over the whole repository: the only writers are
  `netmodel/src/network.cpp`, the only name assertions are
  `netmodel/tests/test_statistics.cpp` (names only, no values), the only value assertion was one
  line of `netmodel/tests/test_ptp.cpp`, and the only documents are this one,
  `sim/docs/validation.md`, `sim/validation/cases/ptp-link-throughput-delay.md` and the two
  `spec-ip-icmp.md` lines that describe the **ip** module's own statistic.
* `ip`'s `IP Interface.Queuing Delay` and `atm`'s switch-port queuing delay are **different
  statistics of different modules**, computed in their own modules from their own queues, and
  neither reads netmodel's. They are untouched by this and their own definitions are their own
  questions.
* no statwire carries this statistic (only `busy`, the collision status and the received power are
  wired), so no process model can be reading it.
* no `.nlm` in the tree selects it, and the only scenario that now does is this case's own, added
  with the comparison.

#### The statistic is now COMPARED, and the case that compares it

`ptp-link-throughput-delay` compares it under two reductions, `mean` and `max`, taking the case
from 7 statistics to 9 and the suite gate from 139 to 141. The reference numbers come from a
re-capture of that case's own scenario on 2026-12-12 with the pattern
`...l1 [0].point-to-point.queuing delay (sec) -->` added to the six it already exported (six
patterns, seven values - the end-to-end delay is exported once and reduced twice). The whole
capture was redone rather than extended, because the earlier run's result containers AND the
scenario's model files were gone from the VM's shared model directory, so the run had to happen
again; that makes the seven values the case already compared a reproduction check on the capture
route, and they came back byte-identical.

The band is **3e-14 s absolute**, which is the same band and the same derivation as the case's end-to-end delay:
`2 * ulp(100.005) = 2.9e-14 s` bounds the difference of two window means formed from absolute
simulation times held as doubles. Ours is integer picoseconds and contributes nothing to it.

MEASURED, both sides, seed 1415 of `ptp-link-throughput-delay`, window `[10.005, 100.005)` s.
The "ours (before)" column is a real run too, not a deduction: the tree at `ee621684` was built in
a scratch copy with the one line that selects this vector added to `build_ptp_model`, and
`netlab-validate run-stats ptp-link-throughput-delay --seed 1415` printed it.

| | reference | ours (before) | ours (after) |
|---|---|---|---|
| rows in the series | 10002 | 10000 | 10000 |
| write instants | `k*10 ms + 1 ms` | `k*10 ms` | `k*10 ms + 1 ms` |
| first and last row | `t = 0` value `Undefined`, terminator at `t = duration` | neither | neither |
| in-window `count` | 9000 | 9000 | 9000 |
| in-window `mean` | 0.001000000000001262 | 0 | 0.0010000000000000501 |
| in-window `max` | 0.00100000000000477 | 0 | 0.001 |

#### What moved in the whole harness: the two new comparisons, and nothing else

`netlab-validate run` over the whole catalogue, the same command on the tree before and after
(GCC 15, the development build - unoptimised, ASan and UBSan):

| | before (`ee621684`) | after |
|---|---|---|
| summary | `145 pass, 0 fail, 4 inconclusive, 0 without reference, 0 error` | `147 pass, 0 fail, 4 inconclusive, 0 without reference, 0 error` |
| verdict | INCONCLUSIVE (`eth-coax-collisions`, unchanged and unrelated) | INCONCLUSIVE, the same four |
| `ptp-link-throughput-delay` | 7 pass | 9 pass |

The two text reports were diffed line by line and the whole difference is the two new comparison
blocks and the summary line: **no other number in any case moved at all**, which is what the
change predicts - nothing else reads this statistic and no event was added or moved. The four
inconclusive comparisons are `eth-coax-collisions`'s, which are open for an unrelated reason
(E-V6's residual, `sim/docs/ethernet.md`). 31 of the tree's ctest suites pass as well (624 s; the
two validation gates were run separately and the three Qt suites need `-DNETLAB_BUILD_UI=ON`), and
`netlab-validate determinism ptp-link-throughput-delay` gives identical numbers over all six
effective partition/thread configurations.

So the two comparisons the case now makes are `mean` -1.2119e-15 s and `max` -4.7701e-15 s
(ours minus theirs) against a 3e-14 s band, with `sd = 0` on both sides over all ten seeds -
nothing in this scenario is random, which is why the whole spread is the reference's
double-precision clock. The capture that produced the reference column reproduced the
2026-12-10 one exactly: all 70 per-seed samples of the seven statistics that were already
compared came back byte-identical, which is what makes the eighth and ninth trustworthy.

The two rows the reference has and we do not are the E-V8 family again - an opening row at `t = 0`
and an end-of-run terminator, on every statistic this module registers - and this capture adds one
fact to that open item: the opening row of a *Sample* statistic with no value yet prints
`Undefined`, not `0`. Both instants are outside every window this project compares over.

## 9. Known limitations / deviations
* Radio `closure` default is planar range based; OPNET's default uses Earth-curvature
  line of sight with geodetic coordinates. Antenna patterns are not modelled (0 dB gains).
* Background-utilisation ("bgutil") stage variants and link failure/recovery are not modelled.
* OPNET samples bit errors by inverting the binomial CMF with one uniform draw; we use the
  rng module's binomial sampler (same distribution, different draw sequence).
* Node failure / recovery (`node_failed`) is carried in `TransmissionData` but never set.
* Packet ids use a 16-bit stream number = node index mod 65536; networks with more nodes may
  issue duplicate packet ids (the packet module's limit).
* Radio receptions whose channel match is `Noise` are kept only as interference; they are not
  counted in receiver throughput or loss statistics.
* `queuing delay (sec)` carries the transmitted packet's own transmission time as well as its
  wait, and its sample is written at the packet's LAST bit - the reference's definition and its
  write instant, both measured, adopted on 2026-12-12 (issue N-V2 above, now closed and
  COMPARED by `ptp-link-throughput-delay`). Two things about it are deviations rather than
  agreements, and both are stated here because neither would fail a test:
  the definition is measured on a POINT-TO-POINT link only and is applied to the bus and radio
  transmitters because this module has one transmitter queue and one `tx_end`, not because the
  reference was measured there; and a transmission still in flight when the run ends contributes
  no sample at all, on both sides, so the last packet of a run can be missing from the series.
* Link `throughput` is no longer one rule for both link kinds, because the reference's is not
  either - see issues N-V1 and E-V9 above, both fixed. A point-to-point direction's is the
  TRANSMITTER's, written as a held level from the first bit of a transmission and returned to
  zero when the transmitter goes idle. A bus's is the union over the medium's RECEIVERS of
  accepted receptions, which makes it agree with the `loss` written beside it; with two receivers
  tapped onto one bus an accepted packet is therefore counted twice, which is inherited with the
  definition. The *receiver channel* throughput follows the kernel definition (accepted packets
  only) as it always did.
* Floating-point bit identity holds across thread counts and partitionings on one platform.
  The radio path (Friis `pow`, `log10` for SNR, `exp`/`log` curve interpolation, `erfc`/`exp`/
  `pow` when the textbook modulation tables are generated at start-up) and the binomial sampler
  depend on the platform's libm; results may differ in the last bits between libm
  implementations (glibc / musl / macOS). Point-to-point and bus timing is integer arithmetic
  and is platform independent.
