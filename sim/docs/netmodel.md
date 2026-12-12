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
| ptp link | `point-to-point.queuing delay (sec)` [dir] | Sample | wait in the transmitter queue before transmission starts |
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
| tx channel | `<kind> transmitter.queuing delay (sec)` | Sample | |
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
  (if nothing is queued), `queuing delay` is sampled at `start_tx` (`start_tx - enqueue time`),
  `throughput` counts the packet and its bits at `end_tx`, queue sizes change on enqueue /
  dequeue.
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

### Issue N-V2 (open, OURS): `point-to-point.queuing delay (sec)` is the waiting time for us and the waiting time plus the service time for them

MEASURED on the reference side, same operating point, 1500 packets, one sample per packet:
every sample is 1 ms (min 0.00099999999999945, max 0.00100000000000033). 1 ms is exactly this
link's transmission time for a 1000-bit packet, and the transmitter's queue is never occupied at
this load - the source offers one packet per 10 ms and a packet takes 1 ms to send. Ours records
`now - enqueued` in `tx_begin`, which at this load is exactly 0.

The two statistics therefore do not measure the same quantity: theirs is the interval from a
packet arriving at the transmitter to its last bit leaving, ours is the interval from arriving to
*starting* to leave. At an operating point with a real queue the two would differ by the service
time of each packet, so the difference is not a constant offset either - it is the whole service
term.

The case does not compare this statistic, because comparing two different definitions is not a
comparison; it collects it (probe `l1_qdl_fwd` in the reference scenario) so that the measurement
above is reproducible.

#### Settled at a loaded operating point (measured 2026-12-12)

A constant arrival process with a constant service time never queues, whatever the utilisation is,
so the case's own parameters cannot reach the point where the two definitions separate and neither
can any run of that scenario. The measurement was taken on the SAME scenario with two attributes
changed - `~/netlab-oracles/opnet/ema/src/nlptpq.em.c`, generated from the case's own
`nlptp.em.c` by `mk_nlptpq.py` so the two cannot drift apart:

| parameter | value |
|---|---|
| link data rate | 1 Mbit/s, propagation delay 2 ms (the case's own) |
| `Packet Size` | `uniform_int (400,1600)` bits - RANDOM, so that "the transmission time of this packet" and "of the one ahead of it" are different numbers and can be told apart |
| `Packet Interarrival Time` | `exponential (0.00125)` s - Poisson, so the queue is occupied |
| source start / run length | 1.0 s / 20.005 s; seeds 1415 and 9265 |

Realised operating point, from the exports themselves: offered 794 and 806 packets/s of mean size
996.6 and 998.5 bits, **link utilisation 0.7913 and 0.8047**, mean number of packets waiting 1.66
and 1.83, peak 16 on both seeds. The queue is genuinely occupied: the reconstructed waiting time
runs from 0 to 14.96 ms with a mean of 2.09 ms.

**The answer, packet by packet over all 30 406 transmitted packets of the two runs:**

| claim | worst deviation over every packet |
|---|---|
| their sample = waiting time + **this packet's own** transmission time | **1.8e-15 s** (double rounding) |
| their sample = waiting time + the **previous** packet's transmission time | 1.24e-3 s |
| their sample = waiting time alone (our definition) | 1.60e-3 s |
| their sample is written at the instant this packet's **last bit** leaves | **0 s, exactly** |
| their end-to-end delay = their sample + the propagation delay | 1.1e-15 s |

So: **yes**, their `point-to-point.queuing delay (sec)` is the waiting time plus the service time,
packet by packet and not merely on average; the service term is the transmission time of **that**
packet, not of the one ahead of it; and the sample is written at the instant the packet's last bit
leaves the transmitter, which is the same statement read off the clock instead of off the value.
The difference from ours is therefore the whole service term and not a constant: over seed 1415 it
is 0.000997 s on average (the mean service time), 0.0004 s at its smallest (the 400-bit packet)
and 0.0016 s at its largest.

The definition is pinned by four numbers and not by one. The reconstruction uses the generator's
`Traffic Sent (bits/sec)` impulses for each packet's arrival instant and size, the link's
`utilization` level for its transmission start and end, the link's `throughput (bits/sec)` for the
size the link saw (identical to the generator's on all 30 406 packets), and the sink's
`End-to-End Delay (seconds)` for the delivery - and the end-to-end delay minus their queuing delay
is the propagation delay to 1.1e-15 s on every packet, which no other reading of the statistic
would give. The reference registers **no** `queue size` statistic on a point-to-point link channel
in this release - every candidate spelling is refused by name with "Statistic name ... is invalid
for specified object" - so the occupancy above is reconstructed from the arrival and transmission
instants rather than read.

Scripts, outside this repository with the reference tooling:
`~/netlab-oracles/opnet/ema/ev8-batch-a.sh` (the run), `nv2-reconcile.py` (the packet-by-packet
reconciliation) and `nv2-queue.py` (the operating point).

**What is still a decision and not a measurement:** which definition we keep. The measurement says
what theirs is; it does not say that ours is wrong, only that the two are different quantities with
the same name. A 1:1 rebuild argues for theirs, and the change is one line of where the sample is
taken - but it is a model change, it belongs with a case that compares the statistic, and no case
does yet.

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
