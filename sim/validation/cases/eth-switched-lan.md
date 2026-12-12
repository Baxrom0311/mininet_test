# Case notes: `eth-switched-lan`

The case itself is **data in code** (`sim/modules/validate/src/case_eth_switched_lan.cpp`, which
also holds its builder), because the harness reads a `ValidationCase` and nothing else; this file
is the long form of its justification, which does not fit in a comment, plus the recipe for the
reference side.

## What the case is

Four stations on four **full-duplex** 10 Mbit/s links into the four ports of one learning bridge.
The stations talk in pairs - s0 <-> s1 and s2 <-> s3 - so every frame crosses the switch between
two different ports, and no frame is ever destined for the LAN it arrived from.

It is the counterpart of `eth-coax-bus-csmacd`: that case puts four stations on one shared medium
and exercises carrier sense, the tap geometry and the attempt counter; this one gives each station
a medium of its own and exercises what the shared medium cannot reach - the **filtering database**,
**store-and-forward delay** and the **per-port queues and loads** of a bridge.

Assembled by `ethernet::EthBuilder` out of the ethernet module's own process models: the station
MAC `ethernet_mac_v2` in full-duplex mode, the point-to-point transceivers `eth_pt_tx`/`eth_pt_rx`,
and the three bridge processes `bridge_dispatch_v2` (the root process: configuration, port map,
dispatch), `bridge_mac_relay_entity_v2` (the relay: service time, filtering database, forwarding)
and `bridge_protocol_entity` (the spanning tree), with a `simple_source`, an
`ethernet_mac_interface` and an `eth_sink_v2` above each station MAC. That is the module graph the
reference `ethernet_station_adv` and `ethernet4_switch_adv` node models are assembled from, which
is the point: the case exercises the real model stack and not a simplified stand-in.

Runner: `eth-switched-lan`, in the same file as the case (registered with one line in
`src/runner.cpp`; `src/cases.cpp` gains one line too, so several agents can add cases to the
catalogue without colliding).

## Why there is no `.nlm`

The same reason as the coax case: the `.nlm` model format carries a `netmodel` network and has no
representation for a `process::Network` with FSM-table process models. Nothing about the case
definition would change if the format grew one.

## Every parameter, and why it has that value

| parameter | value | why |
|---|---|---|
| `stations` | 4 | the four-port switch node model is the smallest one that gives **two independent station pairs**. One pair would make the per-port load and the bridge's forwarded count the same number measured twice; two pairs make the forwarded count a sum over flows, so a bridge that dropped or duplicated one flow would show there and not in the station statistics. Four is also the port count `EthBuilder::add_switch` reproduces most faithfully (P0 at the process model's default Fast Start Mode, P1..P3 explicitly Disabled, exactly as the reference node model's port rows). |
| `data_rate_bps` | 1e7 | 10BaseT. At 10 Mbit/s the 1208-bit frame takes 120.8 us, so the two transmission terms dominate the delay and one bit of frame-geometry error is 1e-7 s - 3.3e6 times the band, which is where the sharpness of the delay comparison comes from. |
| `link_delay_s` | 5e-7 | propagation on **one** link. 500 ns is about 100 m of copper at 2e8 m/s, which is the 10BaseT segment limit, so the value is physical rather than arbitrary. Non-zero on purpose, and the end-to-end delay contains exactly **two** of them: that factor of two is what distinguishes an end-to-end delay from a one-hop one, and it is the thing a store-and-forward model can get wrong. |
| `payload_bits` | 1000 | above the 512-bit minimum frame, so no padding is involved and the frame on the wire is exactly `payload + 208` bits, preamble included. It is also the coax case's payload, which makes the two delays directly comparable: 121.05 us for one hop over a bus, 244.6 us for two hops through a switch. |
| `interval_s` | 0.01 | 100 frames/s per station, 400 frames/s through the switch - 4.8 % of one port. More importantly `interval / stations` = 2.5 ms per slot against a switch residence time of 244.6 us, so the relay is never busy when a frame arrives and no output port ever queues. |
| `start_s` | 5.0 | **past the spanning tree.** With `Switch Sim Efficiency` enabled - the default on both sides - the forward delay is 2 s and a port whose Fast Start Mode is Disabled reaches Forwarding after two of them, so P1..P3 forward from about 4 s. A generator that started earlier would have its first frames filtered by a Listening or Learning port, which is a transient the case does not want in the window. Station *i* starts one slot later than station *i-1*, which is what staggers the four flows. |
| `service_rate_pps` | 500000 | the bridge's `Packet Service Rate`, the default of the reference node model and of our `BridgeConfig`. It is a *parameter of the case* rather than an implicit default because the end-to-end delay contains exactly one service time (2 us of the 244.6 us), so the number has to be justified on both sides; the runner writes it onto the dispatch explicitly, so an edit to the parameter reaches the model instead of being silently ignored. |
| `warmup_s` / `duration_s` | 10.0005 / 100.0005 | the warm-up has to clear two transients, and the second one is the easy one to miss: the **first frame of each pair is flooded**, because the bridge has not learned its destination yet (s0's frame at 5.0 s and s2's at 5.005 s), and a flooded frame costs three forwarded copies instead of one. Measured on a short variant whose warm-up was 5.0005 s - past the first flood but not the second - the bridge's forwarded frame rate reads 400.2 instead of 400 and port 1's load 120920.8 instead of 120800. 6.0005 s already clears both; 10.0005 s is the margin. Beyond that, the measurement window `[10.0005, 100.0005)` holds 9000 frames per station - 36000 compared delay samples - which is plenty for an exact quantity. Both ends are **offset by 0.0005 s off the sources' write instants**, which is the rule the coax capture produced (`sim/docs/validation.md` section 8, step 4): station *i* writes at `5.0 + 0.0025 i + 0.01 k`, so the nearest write instant to either edge is 500 us away, against a measured reference clock drift of 0.2 ps. The two ends are offset by the *same* amount, so the window length stays a whole number of intervals (90 s = 9000 of them) and the four sums stay exact. |
| `seeds` | 1, 9001, 17001, ..., 73001 | ten widely separated seeds, the same list as the coax case and the same list on the reference side, so the runs are paired. **They are not ten replications, and that is MEASURED rather than assumed:** below their provenance header the ten reference staging exports are byte-identical - one md5 for all ten, every sample line of all six vectors included - and differ only in the seed, the date and the seed inside the recorded command; on our side all ten give 950166 events and a byte-identical `run-stats` listing. The seed reaches nothing either side samples, so each side carries **one distinct observation reproduced ten times**. What the ten runs buy is end-to-end reproducibility of both pipelines; what they cannot buy is a confidence interval, and this case claims none (see "The reference side" below). Separated rather than consecutive because the reference simulator's seed stream was checked for an ordering effect on 2026-12-10 (`sim/docs/validation.md` section 12) and this is the form that check settled on. |
| `partitions` / `threads` | 1 / 1 | **a deliberate choice with a cost, and it is not "the model cannot be cut".** It can: the switch's modules share the bridge's state cells and must stay together, but a full-duplex point-to-point link may cross a partition, and the runner does place station *i* on partition `i % partitions`. What makes a cut pointless here is the *lookahead*: the only inter-partition path is a 500 ns link, so a conservative engine would pay about 180 million barriers over the 90 s window to produce numbers that are bit-identical by construction. The cut is therefore exercised by `netlab-validate determinism` on this case (which is where a partitioning bug would show) and not by the suite, which runs the case once. |

## Why this operating point and not a loaded one

The same argument as the coax case, for the same reason. Every station offers a *periodic* stream,
the streams are staggered by `interval / stations` = 2.5 ms, and a frame occupies the switch for
244.6 us plus an interframe gap. So:

* all six numbers are **exact**, and a disagreement with the reference simulator is a modelling
  difference and not noise. No equivalence band has to be argued statistically;
* the mechanisms that *are* exercised - the store-and-forward delay, the filtering database, which
  object owns the MAC header, what `Load` counts on a bridge port - are exactly the ones whose
  definition the two simulators could disagree about;
* the congested regime has no closed form: a switch with several flows contending for one output
  port is an M/G/1-ish queue whose delay depends on the arrival process, so a loaded switched case
  can only be validated *against the reference simulator*, which is a separate case.

The builder refuses the case outright if `interval / stations` does not exceed two frame times plus
two link delays plus one relay service time plus one interframe gap, and refuses a `start_s` that
is not past the spanning tree's two forward delays. So the operating point cannot drift into
queueing, or into the convergence transient, through a parameter edit while the analytic reference
quietly stays the same.

To reach the loaded point later: lower `interval_s`, or point several stations at one destination
so that one output port is oversubscribed. `Bridge.Traffic Dropped (packets)` and the
`Switch Output Port.*` statistics (`Queuing Delay (sec)`, `Buffer Usage (packets)`) become the
interesting numbers, and they are the ones our module does **not** implement yet
(`sim/docs/ethernet.md` section 6: QoS output-port queues are not implemented), so that case needs
the model extended first and is not simply a parameter change.

## The six numbers

| statistic | reduction | value | derivation |
|---|---|---|---|
| `(global)` `Ethernet.Delay (sec)` | mean | 244.6 us | `2 x (1000 + 208)/1e7 + 2 x 5e-7 + 1/500000`. The frame is transmitted **twice** (the bridge is store-and-forward), propagates over **two** links, and waits **once** for the bridge's MAC relay entity. The statistic spans the sending MAC's encapsulation to the receiving MAC's decapsulation, and a bridge port does not decapsulate a data frame, so the frame carries its original submit instant across the switch. |
| `s0.mac` `Ethernet.Load (bits/sec)` | sum/time | 100 kbit/s | `payload / interval`: what the station MAC was handed by its LLC - a **payload**. |
| `s1.mac` `Ethernet.Traffic Received (bits/sec)` | sum/time | 100 kbit/s | the same load arriving. s1 is addressed by s0 alone and the statistic counts the decapsulated payload, so this and the line above together say that the switch loses nothing and duplicates nothing - and that s1 accepts only what is addressed to it, since a flooded frame would add s2's and s3's traffic. |
| `sw.mac_1` `Ethernet.Load (bits/sec)` | sum/time | 120.8 kbit/s | `(payload + 208) / interval`: the same traffic 20.8 % larger, because what the relay hands a port MAC is the whole **frame** - the port MAC does not re-encapsulate it. The ratio of this to s0's load is the comparison: it says the two simulators agree about which object owns the MAC header. |
| `sw.eth_switch` `Bridge.Traffic Forwarded (packets/sec)` | sum/time | 400 /s | `stations / interval`: **one** forwarded copy per frame. This is the test of the filtering database rather than an assumption about it - an unlearned destination would be flooded to the other three ports and this would read 1200. |
| `sw.eth_switch` `Bridge.Traffic Forwarded (bits/sec)` | sum/time | 483.2 kbit/s | `stations x (payload + 208) / interval`. With the frame rate above it also says no frame changed size crossing the bridge: a bridge that tagged or re-padded would show here and not in the packet rate. |

`sim/modules/validate/tests/test_cases.cpp` recomputes all six from the case's parameters, so the
checked-in `analytic.ref` cannot drift away from its stated derivation, and the delay's band is
pinned there to `2 * ulp(duration_s)`.

**Six statistics, two independent scales - say it that way and not "six independent quantities".**
Every one of the six is measured on a different object and reached through a different code path,
which is why all six are worth comparing: the sending MAC, the receiving MAC, a switch port MAC and
the bridge's relay are four different pieces of model, and a defect in any one of them shows in its
own row and nowhere else. But as *numbers* the six carry one time and one rate: 244.6 us, and 400
frames/s through the switch times a constant that is known in advance (1000 bits at the station
MACs, 1208 at the port MAC, 1 and 1208 at the bridge). The case's tests assert those ratios on the
**reference's** own numbers (1208/1000 and 1208 to 1e-12), so the relations are checked rather than
assumed - but a reader should take the table to say "six statistics on five objects agree, and they
are consistent with one frame rate and one frame delay", not "six independent measurements agree".

## What is deliberately NOT compared, and why

**`Bridge.Traffic Filtered (packets)`.** The case was asked to compare "traffic forwarded vs
filtered if both sides register it". They register it - both name it exactly
`Bridge.Traffic Filtered (packets)`, `OPC_STAT_LOCAL`, on the dispatch's module - but in this
scenario **neither side ever writes it**, and that is measured rather than assumed:

* on the reference side, a 15 s run of the scenario (seed 1, the probe route) was exported **twice**
  for this one statistic, because the two exports say different things and the weaker one came
  first. The summary row exists with **every column empty**, the element count included, which is
  one of the three "registered but never written" shapes `build_reference` refuses by name
  (`sim/docs/validation.md` section 12) - but a summary cannot tell "never written" from "one
  sample of 0 at t = 0". The series export of the same vector settles it: `Number of values 2`,
  which is one `Undefined` row at t = 0 and the `Vector end` terminator, i.e. **zero samples**.
  Our own run directory held no vector for it at all until 2026-12-12; since the opening row landed
  (`sim/docs/validation.md` section 22) it holds **exactly one row, at t = 0, carrying no value**,
  which is the same shape their series has minus the converter's terminator. Both sides therefore
  now say "registered, never written" in the same way. It does not make the statistic comparable:
  no reduction turns a no-value row into a sample, so `mean`, `min`, `max`, `last` and
  `time-average` of our vector are still errors and `sum` and `count` are still the legitimate zero
  of an empty window, while `build_reference` still refuses the reference's empty summary by name;
* and the reason it is never written is structural, not accidental. Reading the reference's relay
  and ours side by side: a frame is counted as filtered when it arrives on a port whose
  spanning-tree state is **Blocking, Learning, Listening or Disabled**, or when it is rejected by
  a **VLAN ingress or egress rule**. A frame whose destination is on the port it arrived from is destroyed **without**
  being counted - on both sides. With one station per port, every destination learned, every port
  forwarding and no VLANs, none of those paths is taken, and the frames of the convergence
  transient are outside the window by construction (`start_s` = 5 s).

What would make it comparable, in order of cost: a port held in Blocking or Listening by a second
bridge; a port-based VLAN configuration whose ingress or egress rule rejects a flow; or a window
that deliberately includes the convergence transient (which would make every other number
statistical and is the wrong trade for this case). Each is a *different* case with a different
claim.

One candidate disagreement was chased down here and **does not exist**, which is worth recording
because the opposite would have been a defect of ours: an administratively disabled port. The
reference's relay counts a frame as filtered when the spanning-tree state of its ingress port is
Disabled, and our relay's early return on an inactive port looks as if it would skip that count.
It does not matter, because the frame never reaches either relay: the reference's dispatch refuses
an entity from a port whose `active` flag is false *before* anything else and counts it as
`Bridge.Traffic Dropped (packets)`, and our dispatch does exactly the same. The two models agree
on all five paths - the four that count a frame as filtered, and the inactive port that counts it
as dropped instead - and they also agree on the one path that counts nothing at all, a frame
destined for the LAN it arrived from.

**`Switch Output Port.*` (`Queuing Delay (sec)`, `Buffer Usage (packets|bytes)`,
`Traffic Dropped`) and `Bridge.Traffic Dropped (packets)`** are not compared either: our module
does not implement the QoS output-port queues those belong to (`sim/docs/ethernet.md` section 6),
and at this uncongested operating point they would all be zero or empty anyway. They are the
numbers the *loaded* switched case needs, which is why that case needs the model extended first.
For `Bridge.Traffic Dropped (packets)` there is one more honest limit to record: this capture says
**nothing** about it either way. The scenario's probe list carries no probe for it, so the
conversion that asked for it came back with a column header and no row - the "pattern matched
nothing" outcome, not a measurement. (Our side does write it, 36000 zeros over the window and a
sum of 0; reading the two dispatch models side by side says theirs writes zeros on the
non-dropping paths as well, so the two shapes are expected to agree, but expected is not measured
and this case does not claim it.)

**The last sample of each MAC rate vector.** The reference's station and switch-port MAC rate
vectors (`s0.mac` and `sw.mac_1` `Ethernet.Load (bits/sec)`, `s1.mac`
`Ethernet.Traffic Received (bits/sec)`) end with **two rows of value 0 at exactly `t = duration`**
and ours end at the last real write - 19004, 28505 and 19008 value rows against our 19002, 19002
and 19006. The global delay and both `Bridge.Traffic Forwarded` rate vectors have no such pair
(38001 and 76010 on both sides). It is issue **E-V8** in `sim/docs/ethernet.md`, measured there to
be an end-of-run flush of those statistics rather than an artefact of the run length, and it is
**inert for every reduction this case declares**: the window `[10.0005, 100.0005)` is half-open at
the top, so those rows are outside it, and the in-window counts then match exactly on five of six
(36000, 18000, 18000, 72000, 72000; the sixth is E-V7's 27000 against 18000). It is **not** inert
for `last` or `time-average`, which by `sim/docs/validation.md` section 1 deliberately do look at a
sample sitting exactly on `duration`, so a future case must not reduce one of these statistics that
way over a window ending at the run length and read the result as a traffic difference.

**`Ethernet.Traffic Received (bits/sec)` is compared with `sum-per-time` and that is not an
accident.** The same capture showed that its *series* disagrees: three rows per received frame on
the reference side against our two (issue **E-V7** in `sim/docs/ethernet.md`). `sum` and
`sum-per-time` are identical; `count` differs by 1.5x and `mean` by 50 %. The reduction this case
declares was chosen before the capture, for the reason given in the table above (it is the carried
load, which is a sum over the window), and it is left as it is - but a future case must not reduce
that statistic with `mean` or `count` and read the result as a disagreement about traffic.

## The reference side: CAPTURED (2026-12-10)

All six numbers are captured from the reference simulator, from ten runs of a scenario that exists
on its side, and all six agree:

| statistic | reduction | reference | ours | difference | band | verdict |
|---|---|---|---|---|---|---|
| `(global)` `Ethernet.Delay (sec)` | mean | 0.00024459999999876112 s | 0.00024459999999997824 s | 1.21713e-15 s | 3e-14 s | pass |
| `s0.mac` `Ethernet.Load (bits/sec)` | sum/time | 100000 | 100000 | 0, bit-identical | 1e-7 | pass |
| `s1.mac` `Ethernet.Traffic Received (bits/sec)` | sum/time | 100000 | 100000 | 0, bit-identical | 1e-7 | pass |
| `sw.mac_1` `Ethernet.Load (bits/sec)` | sum/time | 120800 | 120800 | 0, bit-identical | 1.208e-7 | pass |
| `sw.eth_switch` `Bridge.Traffic Forwarded (packets/sec)` | sum/time | 400 | 400 | 0, bit-identical | 1e-9 | pass |
| `sw.eth_switch` `Bridge.Traffic Forwarded (bits/sec)` | sum/time | 483200 | 483200 | 0, bit-identical | 4.832e-7 | pass |

Every one of the ten runs on each side gives the same number to the last bit - zero spread on
*both* sides - so the verdict takes the exact branch of the rule (`|d| <= Delta`) and no t-test is
involved. **What the zero spread is, exactly:** the seed is inert here, measured as described in
the `seeds` row above, so the ten runs are one observation reproduced ten times on each side rather
than ten draws from a distribution with a very small variance. The distinction matters for what may
be claimed: this capture supports **no** confidence interval on either side and the case states
none; the whole weight of the verdict is on one comparison of two deterministic numbers against a
band that comes from arithmetic. The ten runs are still worth their cost - they are what shows the
reference pipeline (scenario, run, six conversions, parser, reduction) to be reproducible end to
end, which is the failure mode that would otherwise be invisible - but they are not ten
independent confirmations of the model. The band argument was written before the capture and is not revisited by it: the five
rate statistics are integer counts of integer bit totals over a window that is a whole number of
picoseconds, so their bands only absorb the export's formatting, and the delay's 3e-14 s is
`2 x ulp(duration_s)`, which the measured 1.2e-15 s clears by 24.6x. What the capture *added* to
that argument is a confirmation of its mechanism in a second, independent scenario: the reference's
36000 in-window delay samples take exactly four distinct values, one per binade of `t`, the largest
0.71 ulp(t) off the closed form (0.72 in the coax capture), and their count-weighted mean
reproduces the captured number to 8e-19. The table and the derivation are in
`sim/docs/validation.md` section 6; `sim/validation/reference/eth-switched-lan/opnet.ref` holds
the numbers and their provenance.

How each one is reached: `Ethernet.Delay (sec)` is the one statistic the installed station MAC
registers **globally** as well as locally, and the global one appears under the bare hierarchical
name with no node path; the other five are **local** and the probe route reaches them, with the
module in the name (`...s0.mac.Ethernet.Load (bits/sec)`,
`...sw.mac_1.Ethernet.Load (bits/sec)`,
`...sw.eth_switch.Bridge.Traffic Forwarded (packets/sec)` and so on). All six patterns matched on
the first capture.

### The scenario, and how it was built

### The scenario, and how it is rebuilt

It is **not** built in the GUI. It is written as a program: `NLSWgen.em.c`, outside this repository
with the reference tooling in `~/netlab-oracles/opnet/ema/`, writes the network model, its probe
list and the two repaired copies it needs straight into the simulator's model directory. The recipe
is `sim/docs/validation.md` section 13 and the case's own `opnet_note`; what the scenario *is*,
numerically:

* a fixed subnet `lan` holding four `NLSWsta` nodes `s0..s3` and one `ethernet4_switch_adv` node
  `sw`, joined by four `10BaseT` duplex links (`OBJ_NT_PTDUP_LINK`) whose `data rate` is 1e7 and
  whose **`delay` is set numerically to 5e-7 s**. That last point is load-bearing: left alone,
  `delay` is the symbol "Distance Based" and the propagation delay would be computed from the
  nodes' geographic positions and the link model's `Propagation Speed`, which is not a number this
  case wants to depend on. Link *i* binds `sw.hub_tx_<i>`/`sw.hub_rx_<i>` to
  `s<i>.hub_tx0`/`s<i>.hub_rx0`;
* per station three promoted attribute values: `Lowest` = `Highest Destination Address` = the pair
  partner's index (0<->1, 2<->3), and the compound `Traffic Generation Parameters` set to Start
  Time `constant (5.0 + 0.0025 i)`, ON State Time `constant (1e+06)` (longer than any run, so the
  source never leaves the ON state), OFF State Time `constant (0)`, Interarrival Time
  `constant (0.01)` and **Packet Size `constant (125)` - which is 125 BYTES.** That unit is the
  trap the coax case paid for: the station model's own documentation calls the field a length in
  bits, and a Packet Size of 1000 produces an 8208-bit frame. The generator program takes the
  payload in **bits** and divides by 8 itself, refusing a payload that is not a whole number of
  bytes;
* the station model's own documentation describes its generator as exponentially distributed, so a
  *constant* interarrival had to be set explicitly rather than relied on. The capture confirms it
  was: a delay with zero variance over 36000 samples is only possible with a constant offered
  process and an uncongested switch;
* the switch's `Bridge Parameters` and `Switch Port Configuration` are left at the node model's own
  defaults - Packet Service Rate 500000 packets/s, BPDU Service Rate 100000, aging time 300 s,
  spanning tree RSTP, port row P0 at the process model's default Fast Start Mode and P1..P3
  explicitly Disabled - which is exactly what `EthBuilder::add_switch` reproduces. Nothing about
  the switch is configured on either side, which is the strongest form of correspondence
  available: both sides are running their own defaults and the defaults agree;
* a probe list of the same base name, every probe with `capture mode "normal"` so that each vector
  is the raw sample series and not a bucket grid. It carries more probes than the case compares
  (every station's load, received traffic and delay; every switch port's load and received
  traffic; the bridge's forwarded, filtered and received traffic), because an extra probe costs
  nothing and a second capture does.

### The two repaired copies, and why the installation is never written to

`ethernet_station_adv` contains a module whose process model is `sink`, and the installed
`sink.pr.m` of this installation is damaged: it carries a second **unconditional** transition out
of `DISCARD`, so the FSM is ambiguous and any node containing it aborts the run on the first packet
the sink receives (`sim/docs/ethernet.md` issue **E-V4**, found by the coax case). So `NLSWgen`
writes two repaired **copies** into the model directory and never touches the installation:

* `NLSWsink.pr.m` - `sink` with that one transition removed, nothing else changed;
* `NLSWsta.nd.m` - `ethernet_station_adv` with its `sink` module's `process model` attribute
  pointed at `NLSWsink`. The MAC, the LLC interface and the bursty generator are the installed
  ones.

(`nlfix.em.c` already writes the same repair as `nl_sink`/`nl_ethcoax_station` for the coax case.
This case writes its own copies under its own `NLSW` prefix rather than depending on those,
because the model directory is shared with other agents and a name without a prefix is a collision
waiting to happen.)

Honest limit: the repair is applied **pre-emptively**, on the strength of E-V4 and of the fact
that `ethernet_station_adv` contains a `sink` module whose process model is the damaged one and
that its LLC interface does hand every received payload to it. The unrepaired node model was not
run, so this scenario is not an independent confirmation of E-V4 - it is a second scenario that
would have hit it. What the repair cannot have moved is any compared number: the sink registers
only `Traffic Sink.*` statistics, none of which this case compares, and the repair removes exactly
one transition out of `DISCARD` and changes nothing else.

### The MAC addresses are auto assigned, and that is checked rather than assumed

The destination of each generator is given as an **integer**, and the station MAC addresses are
auto assigned, so which address each station gets decides whether a frame is forwarded to one port
or flooded to all of them. The switch's four port MACs draw from the same pool, so the ordering
matters: the stations are therefore created **before** the switch in the model.

That is not left as an assumption. A wrong destination is an address the bridge can never learn,
so every frame would be flooded to the other three ports, every station's reception filter would
reject what it got, and the capture would show it unmistakably: the forwarded frame rate would
read 1200 instead of 400 and every `Traffic Received` row would be empty. The 15 s verification
run shows 400 and a full reception on every station.

### Which names were used, and which were measured

| what | name | how it is known |
|---|---|---|
| the end-to-end delay | `Ethernet.Delay (sec)`, bare, no node path | the installed `ethernet_mac_v2` registers this name once `OPC_STAT_LOCAL` and once `OPC_STAT_GLOBAL`; the capture carries the global one under the bare hierarchical name, like the coax MAC's |
| a station MAC statistic | `lan.s<i>.mac.Ethernet.<statistic>` | MEASURED on this scenario: a probe that names a module produces `<subnet>.<node>.<module>.<group>.<statistic>`, annotation `<module> of <subnet>.<node>` |
| a switch port MAC statistic | `lan.sw.mac_<i>.Ethernet.<statistic>` | the same, with the switch node model's own module names (`mac_0..mac_3`) |
| a bridge statistic | `lan.sw.eth_switch.Bridge.<statistic>` | MEASURED: the relay and the spanning-tree entity are **child processes** of the dispatch, so their statistics carry the dispatch module's name (`eth_switch`) and the group `Bridge` |

Our own module registers the same spellings (`sim/docs/ethernet.md` section 3), so a captured
export lines up with our owners and names without a translation table.

### Rebuilding and re-capturing

    # inside the VM, from the model directory
    op_mkema -m NLSWgen
    NLSWgen.dev32.i0.em.x NLSW-lan4 4 5e-7 0.01 1000 5.0 1e7

    # from a checkout, with the staging root OUTSIDE the repository
    NETLAB_OPNET_TOOLS=$PWD/sim/tools/opnet \
        ~/netlab-oracles/opnet/ema/capture-eth-switched-lan.sh

and then copy only `opnet.ref` into `sim/validation/reference/eth-switched-lan/`.

**Why that script and not `netlab-validate capture-reference eth-switched-lan --reference-root
~/netlab-oracles/opnet/ema/refroot`, which does the same thing:** the number of VM calls.
`fetch_reference.sh` makes 1 + 6 + 1 calls per seed, which is 80 queue slots for a ten-seed
capture, and the in-VM poller is a single-threaded resource shared with other agents - during this
capture its queue held up to six other agents' batches. The script submits ONE batch per seed (the
run, the six conversions, the cleanup), and the commands inside it are exactly the ones
`fetch_reference.sh` builds, checked with `NETLAB_DRY_RUN=1`; each staging file records the
commands it came from. The three `meta` lines that `capture-reference` would have added
(`captured-by`, `statistic-selection`, `case-duration`) are written onto `opnet.ref` afterwards,
and `captured-by` names the script rather than claiming the CLI route. What it cost: nothing the
harness checks, and `meta case-duration` is what `run_case` needs to refuse a window edit after a
capture.

The staging files are the reference simulator's own converter output (10 files, 6 MB each) and stay
outside the repository. Re-deriving the numbers needs no VM:

    netlab-validate parse-export --case eth-switched-lan --out <file> <the ten staging files>

reproduces every `value` and `sample` line, so a parser fix is re-applied to the old capture for
free.

Every file the generator creates in the VM carries the prefix `NLSW` - sources, models, probe
lists, result containers, exports - because the model directory is a single shared resource, and
each seed's result container is deleted as soon as its text has been written.
