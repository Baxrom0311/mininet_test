# netmodel: nodes, links, transceivers and the transceiver pipeline

Library `netlab_netmodel`, namespace `netlab::netmodel`, module dir `sim/modules/netmodel`.
Depends on `core`, `kernel`, `packet`, `rng`, `results`, `model` through their public headers only.

This is a behaviour specification written from a first-hand study of the reference OPNET Modeler 14.5
installation. Everything is restated in our own words; no reference code, text or file is reproduced.
Where our behaviour deliberately differs from the reference the difference is marked **Deviation**.

## 1. What was studied (and how)

| Area | Reference material inspected (read-only) | Learned |
|---|---|---|
| ptp pipeline | the four default stage sources of the generic point-to-point link in the standard `links` model directory, the distance-based delay helper, the `oms_pipeline` support header, the link model files `point_to_point_link_adv`, `ppp_adv`, derived `PPP_DS1`/`T1` (`strings`) | stage order and formulas, attribute names, the 1e15 "Distance Based" sentinel, link attribute defaults |
| bus pipeline | the six default bus stage sources, link models `bus_adv`, `bus_tap_adv`, `bu_adv`, `tp_adv` | order, collision rule, per-metre delay |
| radio pipeline | all fourteen default radio stage sources in the `wireless` model directory, the radio channel-state header, three `.md.m` modulation files and `isotropic.pa.m` (decoded with `strings`/`xxd`/struct) | every formula, the lock semantics, table layout |
| reserved TDAs | the kernel header that numbers the reserved transmission data attributes of all three pipelines | which quantity each stage reads/writes, which the kernel provides |
| manual | on-line manual chapters "Communication Link Models" (pipeline mechanics, ptp and bus pipelines, NONE defaults), "Radio Transceiver Pipeline" (overview, TDAs, stages 0-13, default models, NONE defaults), "Node Reference" (ptp/bus transmitter/receiver objects and channel objects: attributes, defaults, statistics and their update events), "Network Reference" (link attributes and defaults), "Wireless Objects" (radio receiver/transmitter objects and channels), "Trajectories", "Modulation Curve" EMA table | stage timing, defaults, statistic names/semantics/update events, coordinate and mobility rules |
| node models | ~400 standard node models (`strings`), e.g. the wireless station, ethernet station and coax station | statistic-wire source names, promoted channel statistic names, attribute order of the transceiver stage attributes |

Facts corrected against the task statement: the radio stage numbering is **8 = interference noise, 9 =
background noise** (the manual numbers them so; node-model files list the attributes as bkgnoise then
inoise, which is display order only); the bus pipeline is **txdel, closure, propdel, coll, error, ecc**.

## 2. Objects

### 2.1 Node
A named container of modules placed at a position (section 8). Module kinds:

| kind | role |
|---|---|
| processor / queue | user logic (`ProcessFn`); sources and sinks of packet streams, statistic wires and self events |
| point-to-point transmitter / receiver | one channel per link channel; attached to one ptp link end |
| bus transmitter / receiver | attached to one bus through a tap |
| radio transmitter / receiver | no link object; the medium is implicit (receiver groups) |

Connections inside a node:

* **packet stream** `(src module, src index) -> (dst module, dst index)` with an optional fixed delay;
  100 % reliable, unbounded, in order for equal delays. Transmitter input stream `j` feeds channel `j`;
  receiver channel `j` forwards on output stream `j`.
* **statistic wire** `(src module, source statistic) -> (dst module, input index)`: every new value of
  the source replaces the destination's stored input value and, if a trigger fires, delivers a statistic
  event. Triggers (defaults from the reference): rising edge on, falling edge on, repeated value off,
  zero crossing off, low/high threshold off. Transceiver channels are the only non-process sources;
  their sources are named `<kind>.<statistic>` (`point-to-point transmitter.busy`, `bus receiver.collision
  status`, `radio receiver.received power (W)`, ...), optionally prefixed by `channel [i].`.
* Antenna modules: **Deviation** — not modelled; both antenna gains default to 0 dB (isotropic), which is
  also the reference default when no pattern is attached.

### 2.2 Transmitter channel (ptp, bus, radio)
Attributes and reference defaults: `data rate` 1024 bit/s, `packet formats` "all formatted, unformatted",
`pk capacity` 1000 packets, `bit capacity` infinity. Radio adds `bandwidth` 10 kHz, `min frequency`
30 MHz, `power` 100 W, `spreading code` disabled; the radio transmitter module carries `modulation`
(default `bpsk`).

Behaviour: a FIFO server. A packet arriving on stream `j` is inserted into channel `j`'s queue; if either
capacity would be exceeded it is dropped and `overflows` is incremented. The head packet starts
transmission when the channel is idle; its end-of-transmission is `start + tx_delay` (stage txdel),
after which the next queued packet starts at once. A packet whose format is not in `packet formats` is
discarded when it reaches the head of the queue (link consistency).

### 2.3 Receiver channel
Attributes: `data rate` 1024, `packet formats`; the receiver module carries `ecc threshold` (0.0, range
[0,1]). Radio adds `noise figure` (1.0, >= 1), `modulation` (`bpsk`) on the module and `bandwidth`,
`min frequency`, `processing gain` (dB; disabled = `10 log10(bandwidth / data rate)`), `spreading code`
and the dynamic `signal lock` on the channel. A fully received packet whose format is not in
`packet formats` is rejected.

### 2.4 Point-to-point link
Attributes (defaults): `data rate` 1024 bit/s (applies to channel 0 of both ends unless the channels set
their own), `delay` 0 s or the special value "Distance Based", `ber` 0, `propagation speed` (speed of
light, 299 792 458 m/s), `channel count` 1, `packet formats` "all formatted,unformatted", `condition`
enabled, and the stage attributes `txdel model` (dpt_txdel), `propdel model` (dpt_propdel), `error
model` (dpt_error), `ecc model` (dpt_ecc). A duplex link is two simplex links sharing attributes.
A transmitter channel feeds exactly one link and a bus transceiver sits on exactly one tap
(`add_ptp_link` / `add_tap` reject a second binding, as the reference editor does).
"Distance Based" = `|pos_tx - pos_rx| / propagation speed`, computed once from the 3-D positions and
then cached as the link delay.

### 2.5 Bus and taps
Attributes: `data rate`, `delay` in **seconds per metre**, `ber`, `channel count`, `packet formats`,
stage attributes `txdel`, `closure`, `propdel`, `coll`, `error`, `ecc` (defaults dbu_*). A tap binds one
node (its bus transmitter and receiver) to the bus at a position (metres along the bus); the kernel
supplies the distance `|pos_tx - pos_rx|` to the pipeline. Every bus receiver on the bus, including the
transmitting node's own receiver (distance 0), is a destination.

### 2.6 Radio
No link object. Every radio transmitter channel owns a **receiver group** computed once before time 0 by
stage 0 (default: every radio receiver channel in the network). Dynamic eligibility (closure, band
overlap, attribute match) is decided per transmission by stages 2-3. A radio receiver channel keeps two
lists of packets currently arriving: valid and noise; stages after power run only for valid packets.

## 3. Pipeline API

A stage is a `std::function` over a per-transmission record (`PtpRecord`, `BusRecord`, `RadioRecord`,
our equivalent of the reserved TDAs). `PtpPipeline`, `BusPipeline`, `RadioTxPipeline`/`RadioRxPipeline`
hold the stages; an empty function means NONE and the kernel assigns the documented default value.
`default_*_pipeline()` return the standard stages. Times inside records are `SimTime` (ps); rates,
powers, gains are doubles. Random numbers come from the receiver channel's own `rng::Rng` stream
`(seed, node, module, channel)`, so error sampling is independent of partitioning and thread count.
`transmission_delay(bits, rate)` = `round_ps(bits / rate)`.

## 4. Stage tables (verified order, inputs, outputs, NONE defaults)

### 4.1 Point-to-point (4 stages, once per transmission)

| # | stage | when | reads | writes | NONE |
|---|---|---|---|---|---|
| 0 | txdel | start of transmission | packet size, tx channel `data rate` | `tx_delay = size/rate` | 0 s |
| 1 | propdel | right after txdel | link `delay` (distance based: positions and `propagation speed`) | `prop_delay` | 0 s |
| 2 | error | end of reception = `start + tx_delay + prop_delay` | link `ber`, size | `num_errors` ~ Binomial(size, ber); 0 if ber==0 or size==0; size if ber>=1 | 0 |
| 3 | ecc | right after error | rx `ecc threshold`, `num_errors`, size, node-failed flag | `accept = !node_failed && (size==0 || errors/size <= threshold)` | accept |

Beginning of reception (`start + prop_delay`) raises the receiver's `busy`. Kernel-provided record
fields: tx/rx/link ids, channel index, start/end tx/rx times, failure/recovery times.
The reference error stage inverts the binomial CMF with one uniform draw; we sample the same
distribution with `rng::binomial` (same law, different draw sequence; irrelevant for parity).

### 4.2 Bus (6 stages; txdel once, the rest per receiver)

| # | stage | when | reads | writes | NONE |
|---|---|---|---|---|---|
| 0 | txdel | start of transmission | size, tx `data rate` | `tx_delay` | 0 s |
| 1 | closure | after txdel, per receiver | - | `closure = true` | true |
| 2 | propdel | after closure | bus `delay` (s/m), `distance` | `prop_delay = delay * distance` | 0 s |
| 3 | coll | each time a packet starts arriving while another is arriving on the channel (one call per pair) | `end_rx` of the earlier packet, now | unless the earlier packet ends exactly now: `num_colls += 1` on both | 0 |
| 4 | error | end of reception | bus `ber`, size | `num_errors` (as ptp) | 0 |
| 5 | ecc | after error | `num_colls`, node-failed, rx `ecc threshold` | `accept = num_colls==0 && !node_failed && error ratio <= threshold` | accept |

`end_rx = start + tx_delay + prop_delay` is set by the kernel before any receiver-side stage runs.
`collision status` is 1 while two or more packets are present at the channel.

### 4.3 Radio (14 stages)

| # | stage | attribute (side) | when | reads | writes | NONE |
|---|---|---|---|---|---|---|
| 0 | rxgroup | `rxgroup model` (tx) | once before time 0 for every (tx channel, rx channel) pair | - | membership; initialises receiver state (`signal lock` off) | empty groups |
| 1 | txdel | `txdel model` (tx) | start of transmission, once | size, tx `data rate` | `tx_delay` | 0 s |
| 2 | closure | `closure model` (tx) | after txdel, per receiver in the group | positions | `closure` (5.1) | true |
| 3 | chanmatch | `chanmatch model` (tx) | after closure | tx/rx `min frequency`, `bandwidth`, `data rate`, `spreading code`, `modulation` | `match` in {valid, noise, ignore}: ignore if bands disjoint, noise if any of the five differ, else valid | valid |
| 4 | tagain | `tagain model` (tx) | after chanmatch (not for ignore) | antenna pattern, geometry | `tx_gain` dB (0 without pattern) | 0 dB |
| 5 | propdel | `propdel model` (tx) | after tagain | `start_dist`, `end_dist` | `start_propdel = start_dist/c`, `end_propdel = end_dist/c`, c = 3e8 m/s | 0 s |
| 6 | ragain | `ragain model` (rx) | leading edge arrives (`start + start_propdel`) | pattern, geometry | `rx_gain` dB | 0 dB |
| 7 | power | `power model` (rx) | right after ragain | `match`, node failed, `signal lock`, `tx power`, bands, `start_dist`, gains | valid packet: becomes noise if the node failed or the channel is locked, else locks the channel; `rcvd_power` (5.2) | P_tx * gains |
| 8 | inoise | `inoise model` (rx) | a packet starts arriving while another is present (one call per pair) | `end_rx` of the earlier, both `match`, both `rcvd_power` | unless the earlier ends exactly now: `num_colls += 1` on both; each valid packet's `noise_accum += other.rcvd_power` | no interference |
| 9 | bkgnoise | `bkgnoise model` (rx) | right after power | rx `noise figure`, rx `bandwidth` | `bkgnoise` (5.3) | 0 W |
| 10 | snr | `snr model` (rx) | start of every constant-SNR segment of a valid packet (arrival, another packet arrives, another packet completes) | `rcvd_power`, `noise_accum`, `bkgnoise` | `snr = 10 log10(P / (N_acc + N_bkg))` dB, `snr_calc_time = now` | 1000 dB |
| 11 | ber | `ber model` (rx) | end of every segment | `snr`, `processing gain`, modulation table | `ber = table(snr + processing gain)` | 0 |
| 12 | error | `error model` (rx) | right after ber | `ber`, segment bits = round((now - snr_calc_time) * rx data rate), `num_errors`, `ecc threshold` | `num_errors += Binomial(segment, ber)`, short-circuited once the threshold is already exceeded; `actual_ber = new errors / segment` (or `ber` for an empty segment) | 0 / ber |
| 13 | ecc | `ecc model` (rx) | end of reception, once per valid packet | node failed, `ecc threshold`, `num_errors`, size | `accept`; releases `signal lock` | accept |

When any packet (valid or noise) completes reception the kernel subtracts its received power from
`noise_accum` of every valid packet still arriving, which ends a segment for them (stages 11-12 close
it, stage 10 opens the next). `ignore` stops the pipeline before stage 4.

## 5. Formulas of the default radio stages

### 5.1 Closure
The reference default is spherical-earth line of sight in geocentric coordinates (occluded when the
tx-rx segment passes below the earth radius or an endpoint altitude is negative); a wireless-LAN global
attribute may select "never occluded". **Deviation**: our frame is a flat local Cartesian frame, so the
default closure is true unless either altitude is negative. Terrain/earth models are custom stages.

### 5.2 Received power
```
lambda     = c / (f_min_tx + BW_tx / 2)                   c = 3e8 m/s
path_loss  = lambda^2 / (16 pi^2 d^2)                      d = start_dist (m); 1 when d <= 0
band_min   = max(f_min_tx, f_min_rx); band_max = min(f_min_tx + BW_tx, f_min_rx + BW_rx)
P_in_band  = P_tx * (band_max - band_min) / BW_tx
rcvd_power = P_in_band * 10^(G_tx/10) * path_loss * 10^(G_rx/10)      [W]
```
Free-space (Friis) with isotropic antennas when the gains are 0 dB and the bands coincide.

### 5.3 Background noise
`N = ((NF - 1) * 290 + 290) * BW * 1.379e-23 + BW * 1e-26` watts (reference constants kept for parity).

### 5.4 Antenna gain
Reference stages rotate the tx-rx vector into the antenna frame and look up a 3-D pattern.
**Deviation**: only the isotropic pattern (0 dB) is built in; patterns are custom `tagain`/`ragain` stages.

### 5.5 Modulation tables
A table is `(ebno_min dB, ebno_spacing dB, ber[0..n-1])`, BER sampled at `ebno_min + i * spacing`.
The shipped reference tables (e.g. `bpsk`, `qpsk`) hold 100 points from -10 dB in **0.38 dB** steps
(-10, -9.62, -9.24, ... 27.62 dB; the manual's "How to Read the Modulation Tables" example confirms
the grid). Lookup clamps the effective Eb/N0 to the table range (reference rule) and **interpolates
linearly** between neighbouring samples (**assumption**: the reference documents the clamping only).
Built-in curves `bpsk`, `qpsk`, `dpsk`, `fsk2`, `fsk2_ncoh`, `msk`, `psk8`, `qam16`, `qam64` are
generated from the standard AWGN closed forms on the same grid (`ebno_min = -10`, spacing 0.38, 100
points). **Deviation**: the reference curve values are not reproduced (its bpsk table starts at
0.3308 at -10 dB where the closed form gives 0.3274); users may register measured curves.

## 6. Scheduling, channel occupancy, partitions

* Channel `j` of a transmitter is busy for `tx_delay` per packet; other channels of the same
  transmitter are independent servers. Packets sent to a busy channel wait in its queue.
* Reception events are kernel messages from the transmitting node to the receiving node: `BeginRx` at
  `start + prop_delay` and `EndRx` at `start + tx_delay + prop_delay` (radio: start/end propagation
  delays). All receiver-side stages run in the receiving node's partition.
* Cross-partition delivery uses `kernel::Context::send` over a declared link whose lookahead is the
  propagation delay (ptp: link delay; bus: `delay * |pos_a - pos_b|` of the two taps). The kernel keeps
  one lookahead per directed node pair, so when several links join the same two nodes (parallel ptp
  links, a ptp link next to a bus, radio) the pair is declared once with the **minimum** of their
  delays. A zero-delay link cannot cross partitions, so the partitioner keeps both nodes of a
  zero-delay link in one partition.
* Every transmission carries a reception id `(tx node, per-node sequence)`; `EndRx` matches arrivals
  by that id, not by packet id, because relays forward the same packet object (one packet id can be
  arriving twice at one channel: once valid, once as noise).
* Packet ids from `ProcessContext::new_packet` come from a per-node generator (16-bit stream = node
  id, so at most 65 536 nodes), which makes ids, and hence every trace, independent of the partition
  layout as well as of the thread count.
* Radio: propagation delay follows the (moving) positions and can be arbitrarily small, so every node
  with a radio transceiver shares one partition unless `Network::set_radio_min_distance(m > 0)` promises
  that no tx/rx pair ever gets closer; then every radio node pair is linked with lookahead `m / c`.
* `assign_partitions(constraints, n)`: union-find over zero-lookahead constraints, components ordered
  by BFS over the link graph from node 0, greedy assignment of each component to the least-loaded
  partition (ties: lowest index). Deterministic and independent of thread count.

## 7. Statistics (registered with `results`)

Owner `<node>.<module>.channel [<i>]`. Names are the runtime names of the reference (as found in node
models and statistic wires; the manual lists some of them without their unit suffix). Probe semantics:
throughput = bits (packets) completed/accepted to date divided by the current time; utilization =
percentage of time busy to date; `busy` and `collision status` are 0/1 steps; `packet loss ratio`
samples 0 (accepted) or 1 (rejected); `queuing delay (sec)` is the time from queue insertion to the end
of transmission.

| object | statistics |
|---|---|
| ptp / bus / radio transmitter channel | `busy`, `overflows`, `queue size (bits)`, `queue size (packets)`, `queuing delay (sec)`, `throughput (bits/sec)`, `throughput (packets/sec)`, `utilization` |
| ptp receiver channel | `bit error rate`, `bit errors per packet`, `busy`, `packet loss ratio`, `throughput (bits/sec)`, `throughput (packets/sec)`, `utilization` |
| bus receiver channel | ptp receiver set plus `collision status` |
| radio receiver channel | bus receiver set plus `received power (W)`, `signal/noise ratio (dB)` |

Update events (reference): tx `queue size`/`overflows` at packet arrival; tx `busy` at transmission start
and complete; tx `throughput`, `queuing delay`, `utilization`, `queue size` at transmission complete; rx
`busy` at reception start/complete; rx `bit error rate`, `bit errors per packet`, `packet loss ratio`,
`throughput`, `utilization` at reception complete; `collision status` at collision begin/end; radio
`received power` at reception start/complete, `signal/noise ratio` and `bit error rate` also at segment
boundaries. Samples are buffered per partition and merged after every `run_until` in
`(time, partition, sequence)` order, so written vectors do not depend on thread count. Process
statistics (`ProcessContext::stat_write`) are registered on first use, also during a parallel run: the
registry keeps entries in a deque under a shared mutex (unique on registration, shared on the record
path).
`Network::write_results(RunWriter&)` writes one vector per enabled statistic and the final value of every
statistic as a scalar.

## 8. Mobility and units

Positions are `(x, y, altitude)` in **metres** in one flat Cartesian frame (**Deviation**: the reference
converts subnet-relative units to geocentric coordinates). A node may carry a segment-based trajectory:
time-stamped waypoints `(t, x, y, altitude)`, linear interpolation between waypoints (reference:
great-circle segments), position held before the first and after the last waypoint (reference rule).
Radio stages read both positions at the start of transmission (`start_dist`) and at the end of
transmission (`end_dist`, trajectories at `start + tx_delay`), so back-to-back packets from a moving
node neither overlap nor leave gaps. Positions never change except through trajectories, so they may be
read from any partition.

## 9. Instantiation from a `.nlm` model (`instantiate(model, options)`)

* Every `model::Node` becomes a node at `(x, y, altitude)` (metres); `altitude` and `trajectory` (list of
  compound `{time, x, y, altitude}`, time in seconds) are ordinary node-model attributes.
* Modules of kind Transmitter/Receiver become transceivers. Module attributes: `medium`
  ("point-to-point" | "bus" | "radio", default point-to-point), `channel count`, and the channel and
  module attributes of 2.2-2.3 (`data rate`, `packet formats`, `pk capacity`, `bit capacity`, `bandwidth`,
  `min frequency`, `power`, `spreading code`, `processing gain`, `ecc threshold`, `noise figure`,
  `modulation`); `channel [i].<attr>` overrides one channel. A promoted node attribute named
  `<module>.<attr>` (or `<module>.channel [i].<attr>`) overrides a module attribute per instance.
* Links: `LinkModel.kind` selects the medium; `rate_bps`, `delay`, BER come from the link model and may
  be overridden by promoted link attributes `data rate`, `delay` (seconds), `distance based` (bool),
  `ber`, `propagation speed`, `channel count`, `packet formats`, `duplex` (bool, default true), the
  stage attributes (`txdel model` ... accepting the default name or `NONE`). A bus is one link whose two
  endpoints are taps at `a position` / `b position` (metres, default 0) plus a promoted list-of-compound
  attribute `taps` of `{node, position, modules}` for further taps. Endpoint modules `a_module`/`b_module`
  name one transceiver of the end (the model validator allows a single module name); the missing
  direction, or both when the field is empty, uses the first free transceivers of the medium in module
  order. The `modules` field of a tap may list both as `"tx,rx"`.
* Resolution order: scenario override > instance assignment > model default; only promoted attributes may
  be assigned (enforced by `model::validate`).
* `options.process_models` maps process-model names to `ProcessFn`; unmapped processors discard packets.
* Nodes are partitioned by `assign_partitions`; the standard statistics of every channel are registered.

The model module needed no change.

## 10. Tests (`netlab_netmodel_tests`)

ptp transfer time == `txdel + propdel` in ps for several rates/sizes and distance-based delay; BER stage
error count against the binomial expectation (20 000 packets x 1000 bits at 1e-3: tolerance 4 sigma =
4*sqrt(n p (1-p))) and the accept/reject split at a threshold; bus collision (two stations within the
propagation window collide at every tap, both rejected, `collision status` toggles; back-to-back pair
does not collide); radio two-node link budget against an independent Friis evaluation (1e-12 relative),
SNR/BER monotone, chanmatch classification; channel occupancy serialisation (three packets back to
back, second channel independent); 16-node chain identical traces for 1 partition/1 thread and 4
partitions/4 threads, zero-delay co-location; `.nlm` round trip (generated model written, loaded,
instantiated, attributes reproduced); registered statistic names per channel kind equal section 7.
Review tests (`test_adversarial.cpp`): parallel ptp links / ptp + bus between one node pair across
partitions (minimum lookahead); radio relays forwarding one packet object (reception ids); double
binding rejected; a disabled node rejects on every medium; ecc boundary and error-count cap; a
four-station bus and a three-node radio broadcast with identical traces for 1 and 4 (3) partitions;
modulation lookup on the 0.38 dB grid; statistic-wire trigger defaults.
