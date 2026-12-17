# ethernet module (netlab::ethernet)

Library `netlab_ethernet`, namespace `netlab::ethernet`, module dir `sim/modules/ethernet`.
Depends on `core`, `kernel`, `packet`, `rng`, `results`, `netaddr`, `netmodel` and `process`.

The behaviour contract is `sim/docs/spec-ethernet-arp.md` (Ethernet part). Section 16b of that
document lists every deliberate deviation and why it is needed; this file describes what the code
provides.

## 1. What it is

The IEEE 802.3 layer written the way an OPNET model is written: FSM tables plus `op_*` KPs on
`netlab::process`, never ad-hoc C++ calling the kernel. Every process model is a
`netlab::process::Process` with a static `FsmDef` (states, transitions in evaluation order,
attributes with their defaults and symbol lists) and executives/conditions bound by name, so
`Network::model_json` prints its state machine like any other model.

| Process model | Module kind | Role |
|---|---|---|
| `ethernet_mac_v2` (`EthernetMac`) | queue, 1 subqueue | the MAC: CSMA/CD half duplex, full duplex, hub and bus attachment, reception filter, VLAN tags, frame bursting |
| `ethernet_hub_v2` (`EthernetHub`) | processor | repeater hub: central deference and collision arbitration, frame repetition |
| `ethernet_mac_interface` (`MacInterface`) | processor | generic LLC: picks destination addresses, builds the `mac_request` ICI |
| `eth_sink_v2` (`EthSink`) | processor | discards everything |
| `eth_pt_tx` / `eth_pt_rx` (`PtpTransmitter`, `PtpReceiver`) | processor | point-to-point transceivers: transmission delay, `busy` statistics, abort, error/ecc stages |
| `eth_bus_tx` / `eth_bus_rx` / `eth_bus_medium` / `eth_defer_v2` | processor | shared coax: per-tap carrier sense and collisions, deference with one interframe spacing |
| `bridge_dispatch_v2` (`BridgeDispatch`) | queue, 2 subqueues | bridge/switch root process: configuration, port map, port costs, bridge identifier, frame dispatch |
| `bridge_mac_relay_entity_v2` (`BridgeRelay`) | child process | relay: service time, filtering database, forwarding/flooding, 802.1Q |
| `bridge_protocol_entity` (`BridgeProtocolEntity`) | child process | spanning tree 802.1D and 802.1w |

`EthBuilder` assembles the node models of the studied library (`ethernet_station_adv`,
`ethernet<N>_hub_adv`, `ethernet<N>_switch_adv`, a coax segment) including the stream and
statistic-wire wiring, so a scenario is a handful of lines:

```cpp
process::Network net{{.seed = 1}};
EthShared shared;
EthBuilder b{net, shared};
auto a = b.add_station("A");            // mac + transceivers + source/mac_if/sink
auto sw = b.add_switch("SW", 4);        // 4 port MACs + the three bridge processes
                                        // (port rows: P0 edge, P1..P3 Fast Start Disabled,
                                        //  as in the studied node models; override all rows
                                        //  with add_switch(name, n, part, {FastStart::...}))
b.connect(a.port, sw.ports[0], {.rate = kRate100M, .delay = SimTime::from_seconds(1e-6)});
```

## 2. Physical layer

A link is a pair of streams between the transmitters and receivers of two nodes, carrying the
propagation delay, plus the channel attributes both MACs read (`data rate`, `delay`, `peer rx`,
`ber`, `ecc threshold`). The transmitter serialises its channel, holds
`point-to-point transmitter.busy` at 1 for exactly `size / rate` (netmodel's 128-bit picosecond
arithmetic, `netmodel::stages::transmission_delay`) and hands the frame to the far receiver at
first-bit time. The receiver holds `point-to-point receiver.busy` at 1 from first to last bit and
delivers the frame **before** the falling edge of that statistic, which is the order the hub and
MAC state machines depend on (spec section 6.2, acceptance test 38). `ber > 0` draws bit errors
binomially and rejects a frame whose error fraction exceeds the receiver's `ecc threshold`
(netmodel's `dpt_error`/`dpt_ecc` semantics); Ethernet links default to an error-free channel.

The bus medium is one process per segment. A tap hands it a frame at the start of the
transmission; the medium derives, for every tap, the carrier-sense and collision statistics at
`|offset_i - offset_j|` and delivers the frame to the taps that heard it without an overlap.

### The coax deference process (`eth_defer_v2`)

It carries no packets. Its whole interface is three statistic wires and one recorded statistic,
and `EthBuilder::add_coax_station` is what wires them:

| wire | direction | carries |
|---|---|---|
| instat 0 | MAC -> defer | `Ethcoax.Frame Waiting`: 1 while the MAC holds a frame it may start transmitting |
| instat 1 | medium -> defer | the per-tap carrier sense, `bus receiver.busy <tap>` |
| outstat 0 | defer -> MAC | `deference`, the level the MAC reads: 1 = do not start a transmission |
| - | recorded only | `Ethcoax.Deference Time (sec)`, the running total of this station's deference |

**Seven states**, three of them forced (they run and leave within one invocation) and four of them
blocking on a statistic interrupt. Deference is raised when the medium goes busy with nothing of
ours waiting, and lowered one interframe gap after it goes idle again:

| state | forced | what it does |
|---|---|---|
| `INIT` | yes | read the attributes, register the two statistics, zero the timers. Writes nothing |
| `DEF_OFF` | yes | deference may go off: bank the interval that ended and write 0 |
| `FRM_WAIT` | no | a frame is waiting on a free medium, deference off: wait |
| `BSY_WAIT` | no | nothing waiting on a free medium: wait for the medium to go busy |
| `DEF_ON` | yes | the medium is busy: write 1 and stamp the start of the interval |
| `FREE_WAIT` | no | deferring: wait for the medium to go idle |
| `SPACING` | no | time one interframe gap, then decide again in `DEF_OFF` |

**Fourteen transitions.** Thirteen of them are the reference's, two of those thirteen read
differently from it, and the fourteenth is ours. Evaluation order is declaration order and
`default` is always tried last. `CHANNEL BUSY` and `FRAME WAITING` are the two wire *levels*,
sampled by the exit executive of the state being left; `BUSY HIGH`/`BUSY LOW` and
`FRAME WAITING LOW` additionally require the interrupt to have come over that wire:

| # | from -> to | condition | note |
|---|---|---|---|
| tr_0 | `INIT` -> `DEF_OFF` | unconditional | |
| tr_1 | `DEF_OFF` -> `FRM_WAIT` | `FRAME WAITING && !CHANNEL BUSY` | **ours**: the reference tests `FRAME WAITING` alone |
| tr_2 | `DEF_OFF` -> `BSY_WAIT` | `!FRAME WAITING && !CHANNEL BUSY` | |
| tr_3 | `DEF_OFF` -> `DEF_ON` | default | |
| tr_4 | `FRM_WAIT` -> `BSY_WAIT` | `FRAME WAITING LOW && !CHANNEL BUSY` | |
| tr_5 | `FRM_WAIT` -> `DEF_ON` | `!(interrupt on instat 0) && CHANNEL BUSY` | **ours**: the reference tests `!FRAME WAITING LOW` |
| tr_6 | `FRM_WAIT` -> `FRM_WAIT` | default | |
| tr_7 | `BSY_WAIT` -> `DEF_ON` | `BUSY HIGH` | |
| tr_8 | `BSY_WAIT` -> `BSY_WAIT` | default | |
| tr_9 | `DEF_ON` -> `FREE_WAIT` | unconditional | |
| tr_10 | `FREE_WAIT` -> `SPACING` | `BUSY LOW`, arming the gap | |
| tr_11 | `FREE_WAIT` -> `FREE_WAIT` | default | |
| tr_12 | `SPACING` -> `DEF_OFF` | the gap's own self interrupt | |
| tr_13 | `SPACING` -> `SPACING` | default | **ours**, and it has no counterpart |

The release at the end of a gap is the point of the whole shape, and it is a **disjunction**:
`DEF_OFF` writes 0 when a frame is waiting **or** the medium is free. A station holding a frame is
therefore released even into a live carrier, which is what IEEE 802.3 clause 4.2.3.2.1 a) requires
("transmission is initiated independent of the value of carrierSense") and what issue **E-V6**
below is about; a station holding nothing is not released at all and tr_3 takes it straight back to
`DEF_ON`. The two-state machine this replaced could not tell the two apart, because nothing wired
the MAC's frame-waiting statistic to it, and released both.

**The three differences, and why each one is there.** All three come from the same place - our
kernel's statistic wires are not the reference's - and none of them is a choice about Ethernet:

* **tr_1 and tr_3.** Our medium publishes carrier sense as a 0/1 level: 1 while anything at all is
  audible at the tap. The reference's is a count of the receptions overlapping there, so its
  deference process gets an edge whenever another station joins or leaves an ongoing
  transmission and ours gets none. A station released under tr_1 into a live carrier would
  therefore keep a deference level of 0 for the rest of that busy period, and its BACKOFF would
  expire later in the same period reading the medium as free - which 802.3 clause 4.2.3.2.1
  forbids. So tr_1 is taken only when the medium is actually free, and a release with the medium
  busy falls through to tr_3, which raises the level again at the same instant. The 0 is written
  first and it is what the MAC acts on, so this cannot take the transmission away from it. This is
  "latent defect 1" of issue E-V6, in the machine that replaced the one it was found in.
* **tr_5.** The reference enables only the falling edge on the frame-waiting wire, so a rising
  edge never reaches it and `!FRAME WAITING LOW` can only be about carrier sense. Our kernel
  updates an input statistic's level when an interrupt is delivered over the wire rather than when
  the source writes it, so a wire with the rising edge switched off would never show a 1 at all;
  the wire carries both edges and tr_5 ignores the rising one instead, which leaves exactly the
  reference's set of transitions live.
* **tr_13.** The reference switches both statistic wires off for the whole of `SPACING` and on
  again on the way out, so nothing but the gap's own interrupt can happen there. In our kernel a
  disabled statistic interrupt is dropped *before* the level behind it is updated, and `DEF_OFF`
  is about to read exactly those levels, so switching them off would leave it reading the medium as
  it was one edge ago. We deliver and ignore instead, which leaves the levels true and the state
  machine unmoved.

**Two more things the reference's shape decides, and we follow it in both.** It has **no
begin-simulation interrupt**, and needs none: `INIT` and `DEF_OFF` are both forced and `DEF_OFF`
decides on the two levels rather than on the edge that woke it, so the first invocation - whichever
statistic interrupt it is - initialises the model and is acted on correctly in the same breath.
And `Ethcoax.Deference Time (sec)` is a **running total**, one sample each time deference is
lowered, each one the sum of every interval so far; the intervals are its successive differences.
Two quirks of that accounting are reproduced rather than tidied, because a statistic is only worth
comparing with the reference's if it is computed the way the reference computes it: the interval
clock starts at zero, so a first `DEF_OFF` that lowers deference banks the whole span since
`t = 0`; and an interval that `DEF_ON` re-stamps without a `DEF_OFF` in between is dropped from the
total rather than added to it.

**`interframe spacing part1`** (bit times, 0 .. 64, default 0) is ours and has no counterpart:
802.3 clause 4.2.7.2 makes Part 1 of the gap a parameter and the reference's behaviour is Part 1 =
0, the whole gap non-deferring. At the default `SPACING` ignores carrier sense completely; a
positive value makes it defer to a carrier arriving in the first Part 1 of the gap - the pending
release is dropped and the gap is timed again from the instant the medium next goes idle - which is
tr_13's other job.

**`Ethcoax.Frame Waiting`** means what the reference means by it, which is *not* "the transmission
queue is not empty": it is 1 while the MAC holds a frame it may start transmitting - one taken off
the queue and not yet put on the wire, or one whose backoff has run out and which has not been
retransmitted yet. `FRM_START` raises it, `TX_START` lowers it, and the `BACKOFF` -> `DEF_WAIT`
transition raises it again, which are the three places the reference changes it.

## 3. Statistics

Registered with the names and the write sequences of spec sections 5.3, 6.3, 10.6 and 11.6:
`Ethernet.Load (packets|packets/sec|bits|bits/sec)`, `Ethernet.Traffic Received (...)`,
`Ethernet.Collision Count`, `Ethernet.Delay (sec)` (local and global),
`Ethernet.Transmission Attempts`, `Ethernet.Burst ON/OFF|Duration (sec)|Size (packets)`;
the twelve `Ethcoax.*` names for a bus MAC (`Frame Waiting` instead of the three burst
statistics, which are a 1000BaseX feature); the hub's `Ethernet.Traffic Received|Forwarded (bits/sec|packets/sec)`,
`Ethernet.Utilization`, `Ethernet.Collision Count`; `Bridge.Traffic Dropped (packets)`,
`Bridge.Traffic Received (bits/sec|packets/sec)`, `Bridge.Traffic Filtered (packets)`,
`Bridge.Traffic Forwarded (packets|bits|packets/sec|bits/sec)`,
`Bridge.BPDU Traffic Sent|Received (bits/sec)` (local and global) and the per-VLAN
`VLAN.Traffic Received|Dropped|Sent (packets/sec|bits/sec)`, registered lazily per VLAN id and
annotated `VLAN <id>`.

Two rules about *who* writes them: a MAC whose transmitter has no link registers nothing at all,
and a MAC writes `Delay (sec)` for every frame it decapsulates - in a station for all traffic, on
a bridge port for the BPDUs and LACPDUs it hands up to the bridge.

## 4. Determinism

* The automatic address pool is resolved from registrations collected before the run, in module
  order, so neither the addresses nor anything derived from them depends on the partitioning. The
  resolution re-reads every registered MAC's `MAC Parameters.Address` attribute at that moment,
  so it cannot matter *when* it happens (the attribute is never written during a run), and once
  it has resolved the pool is frozen: a registration that would change a record ends the
  simulation instead of handing out a second set of addresses.
* `EthShared` is found through a small integer handle in a simulation attribute, never through a
  pointer value, so no model state is address-derived.
* Backoff slots come from the per-process RNG stream; no result depends on wall-clock time,
  pointer values or unordered iteration.
* A hub and its stations, a bus medium and its taps, and a gigabit *half duplex* pair on a
  direct link (which reads its neighbour's frame-burst status) share state cells and must
  therefore share a partition; each of them ends the simulation with a clear message if they do
  not. A full-duplex point-to-point link may cross partitions.
* `tests/test_determinism.cpp` compares a text digest of every statistic sample, scalar and log
  line of a mixed topology (contending hub stations, a switch triangle with a blocked port, a
  coax segment) for 1/2/4 partitions and 1/2/4/8 threads.

## 5. Tests (`netlab_ethernet_tests`)

| File | What it covers |
|---|---|
| `test_frames.cpp` | frame geometry (576/12208/12240 bits), padding, the 12000-bit payload limit, single-frame delay at 10 and 100 Mbps, address assignment order |
| `test_fdx.cpp` | back-to-back timing (`L/R + IFG` apart), both directions at once, duplex mismatch and 10 Gbps resolution, invalid link rate, the reception filter |
| `test_csmacd.cpp` | deference inside the interframe gap, collision/jam/abort/backoff, late collisions, reproducible backoff under saturation |
| `test_hub.cpp` | hub initialisation, deference timing (`link delay + IFS`), forwarding and the optimization switch, collision counting, the closed-form vulnerable window, saturated-medium utilisation against `1/(1+5a)` |
| `test_bus.cpp` | coax statistics (the exact `Ethcoax.*` set), pairwise propagation, carrier sense, collisions, the vulnerable window, a saturated segment, recycling of the medium's boundary interrupt codes |
| `test_bridge.cpp` | edge ports forwarding at once, flooding order, learning, store-and-forward delay, the relay as a FIFO server, aging, same-port drop, single-port bridge, dispatch statistics, port costs, the timer attributes under simulation efficiency, statistics of an unconnected port |
| `test_stp.cpp` | root election by priority and by address, two-switch convergence and data path, a three-switch loop (converged and converging), the node model's port rows and the listening/learning ladder, an administratively disabled port through a failure cycle, two ports of one bridge on one LAN (backup port), a flapping port, the real 802.1D timers, the RSTP `3 x hello` bound, the timer performance checks, root failure and recovery, BPDU addressing and the vector a root port sends, the BPDU delay statistic |
| `test_vlan.cpp` | configuration parsing, isolation of access ports, trunk tagging and the 32-bit size difference, the ingress rule on a trunk, the tag round trip, per-VLAN statistics |
| `test_determinism.cpp` | the mixed topology, partition and thread independence, seed repeatability, an address configured after the link, the frozen address pool, the refusal to split a shared medium |

## 6. Not implemented

QoS output-port queues, MSTP/PVST/LACP, SAR segmentation between different MAC types, HSRP
virtual MACs, background utilisation, IPX, packet-analyzer capture and the spanning-tree info
file written at endsim. The dispatch keeps the hooks (BPDU classification by destination -2/-3/-4,
grouped-port send, the QoS branch in `send_entity`) so they can be added without reshaping the
module.

## 7. Validation against the reference simulator (status 2026-12-10, second session)

`sim/validation` has three Ethernet cases, all built through `EthBuilder`. Two of them sit at a
deliberately uncontended operating point, so that every compared number is exact rather than
statistical; the third is the loaded coaxial segment, where nothing is exact and the aggregate over
a seed list is all there is to compare:

* `eth-coax-bus-csmacd` - four stations on one 10Base2 coaxial segment: the shared medium, the
  tap geometry, the frame geometry and the attempt counter (4 numbers);
* `eth-switched-lan` - four stations on four full-duplex 10 Mbit/s links into the four ports of
  one learning bridge: the store-and-forward delay, the filtering database and what `Load` counts
  on each side of a bridge port (6 numbers). This is the case that reaches the bridge processes,
  which a shared medium cannot.
* `eth-coax-collisions` - six stations per segment on two independent 10Base2 segments, at two
  LOADED operating points (about 30 % and 69 % of the channel), where deference, collisions, the
  truncated binary exponential backoff, the jam and the 16-attempt retransmission limit all fire
  (10 numbers). The traffic that is offered and the traffic that is carried agree to within 0.3 %;
  the collision count, the attempts per frame and - at the loaded point - the frame delay do not.
  That is issue **E-V6** below, and it is a defect of ours.

**The Ethernet layer is now compared with the reference simulator, on ALL THREE cases.** The
comparable scenarios exist on its side - built by EMA programs rather than in the GUI, which is
what closed E-V1 - and each case's `opnet.ref` holds its own runs: ten each for the two
uncontended cases, twenty for the loaded one. The numbers are in `sim/docs/validation.md`
sections 6 and 13. The short form for the two UNCONTENDED cases is that all ten of their
compared statistics agree, each of them exactly, and that both sides are deterministic there, so
the verdict is the exact check `|d| <= Delta` and not a t-test. The loaded case is the opposite
result and the more valuable one: 4 of its 10 pass, 5 fail and 1 is inconclusive, because our
stations collide about 6.5 times less often than theirs at the same offered load (E-V6).

The captures also found three modelling differences of ours that are not disagreements in any
compared number - each one sits in a part of a statistic that no reduction of these cases looks
at: `Ethcoax.Load` is a held
level on the reference side and an impulse on ours (issue **E-V5**), the station MAC's
`Ethernet.Traffic Received (bits/sec)` carries three rows per received frame there and two here
(issue **E-V7**), and their station and switch-port MAC rate vectors end with a pair of zeros at
exactly `t = duration` while ours end at their last real write (issue **E-V8**). All three are
quantified and left unfixed. That the captures found differences in the *shape* of a statistic
while every reduction agreed is the standing lesson of this section: a capture has to be read as a
series before it is reduced.

### The first comparison, and what it says

`netlab-validate run eth-coax-bus-csmacd`, ten seeds on each side (1, 9001, 17001, ..., 73001),
window [10, 100) s, reference numbers from `sim/validation/reference/eth-coax-bus-csmacd/opnet.ref`:

| statistic | reduction | reference | ours | difference | band | verdict |
|---|---|---|---|---|---|---|
| `(global)` `Ethcoax.Delay (sec)` | mean | 0.00012105000000066155 s | 0.00012104999999996998 s | 6.92e-16 s (-5.7e-12 relative) | 3e-14 s | pass |
| `s0.mac` `Ethcoax.Load (bits/sec)` | sum/time | 100000 | 100000 | 0 (bit-identical) | 1e-7 | pass |
| `s1.mac` `Ethcoax.Traffic Received (bits/sec)` | sum/time | 100000 | 100000 | 0 (bit-identical) | 1e-7 | pass |
| `s0.mac` `Ethcoax.Transmission Attempts` | mean | 1 | 1 | 0 (bit-identical) | 1e-12 | pass |

Both sides are **deterministic** at this operating point: all ten runs of ours and all ten runs of
the reference give the same number to the last bit, so the verdict rule takes the exact branch
(`|d| <= Delta`) and no t-test is involved. That is the strongest form this harness can report, and
it is only available because the operating point was chosen to be collision-free.

**No compared number disagrees.** The one non-zero difference among them is the frame delay,
6.9e-16 s on a 1.2105e-4 s quantity - 5.7 parts in 10^12, and it is arithmetic rather than a
modelling difference. Both sides compute the delay as the difference of two absolute simulation
times held as **doubles** (ours in `EthernetMac`: the submit instant goes into the frame as a
double in seconds and is subtracted at reception), so every sample lands on the double grid at
its own instant and carries up to `ulp(t)` of error - 1.4e-14 s for t near 100 s. The reference's
in-window samples take exactly four distinct values, one per binade of t, and the window mean is
their weighted average; the derivation, the measured values and the re-sized band (3e-14 s, from
`2 * ulp(duration)`) are in `sim/docs/validation.md` section 6. (A difference that is *not* in any
of these four numbers did come out of the same capture: E-V5.) The two sides still bracket the
exact closed form: the reference's mean sits 6.6e-16 s above `(1000 + 208)/1e7 + 2.5e-7` and ours
3e-17 s below it.

What this does and does not establish:

* it **does** establish, against the reference simulator rather than against our own arithmetic:
  the frame geometry (payload + 208 bits on the wire, the 64-bit preamble included - counting the
  preamble or not is a 64-bit difference, which would have shown as 6.4 us on a 121.05 us
  quantity), that the delay statistic spans MAC
  encapsulation to MAC decapsulation and contains exactly one tap-to-tap propagation, that the
  offered load statistic counts the payload the MAC was handed and the received-traffic statistic
  counts the decapsulated payload, that nothing is lost or duplicated across a bus, that an idle
  medium costs exactly one transmission attempt, and that a station receives only frames addressed
  to it (s0 is addressed by nobody and its `Traffic Received` is never written on either side);
* it does **not** establish anything about the contention mechanisms. Backoff, the jam signal, the
  collision counter and the deference timer are not exercised at an operating point that is
  collision-free by construction. **That is now the second Ethernet case, `eth-coax-collisions`,
  and it found a real disagreement: issue E-V6 below;**
* and it does **not** establish that the two sides write these statistics at the same *times*. Four
  numbers agreeing over a window is not the same claim as four signals agreeing, and the raw
  series - which the probe route gives us now - says they do not. See E-V5.

### The second comparison: the switched LAN, and what it says

`netlab-validate run eth-switched-lan`, ten seeds on each side (1, 9001, 17001, ..., 73001),
window [10.0005, 100.0005) s, reference numbers from
`sim/validation/reference/eth-switched-lan/opnet.ref`:

| statistic | reduction | reference | ours | difference | band | verdict |
|---|---|---|---|---|---|---|
| `(global)` `Ethernet.Delay (sec)` | mean | 0.00024459999999876112 s | 0.00024459999999997824 s | 1.21713e-15 s (+4.976e-12 relative) | 3e-14 s | pass |
| `s0.mac` `Ethernet.Load (bits/sec)` | sum/time | 100000 | 100000 | 0 (bit-identical) | 1e-7 | pass |
| `s1.mac` `Ethernet.Traffic Received (bits/sec)` | sum/time | 100000 | 100000 | 0 (bit-identical) | 1e-7 | pass |
| `sw.mac_1` `Ethernet.Load (bits/sec)` | sum/time | 120800 | 120800 | 0 (bit-identical) | 1.208e-7 | pass |
| `sw.eth_switch` `Bridge.Traffic Forwarded (packets/sec)` | sum/time | 400 | 400 | 0 (bit-identical) | 1e-9 | pass |
| `sw.eth_switch` `Bridge.Traffic Forwarded (bits/sec)` | sum/time | 483200 | 483200 | 0 (bit-identical) | 4.832e-7 | pass |

Both sides are deterministic here too, and the delay's 1.2e-15 s is the same double-grid
arithmetic as the coax case's 6.9e-16 s - the reference's in-window samples take four distinct
values, one per binade of `t`, the largest 0.71 ulp(t) off the closed form, and their
count-weighted mean reproduces the captured number (`sim/docs/validation.md` section 6 has the
table).

What this one establishes, against the reference simulator and not against our own arithmetic:

* **the delay through a bridge is store-and-forward and the submit instant survives the switch.**
  244.6 us is `2 x 1208/1e7 + 2 x 5e-7 + 1/500000` and nothing else: a cut-through bridge, or one
  that restarted the delay statistic at the ingress port, reads 121.3 us - a factor of two away,
  so this is a structural check and not a tolerance. It also pins the *number of times* the frame
  is transmitted and propagated, and that the relay's `Packet Service Rate` default (500000
  packets/s) means one service time of 2 us per frame on both sides;
* **which object owns the MAC header.** The station MAC's `Load` counts the 1000-bit payload its
  LLC handed it; the switch's egress port MAC's `Load` counts the whole 1208-bit frame, because
  what the relay hands a port is a frame and the port does not re-encapsulate it. The ratio
  1208/1000 is bit-identical on the two sides;
* **the filtering database.** `Bridge.Traffic Forwarded` is 400 frames/s = one copy per frame, so
  every destination was learned and nothing was flooded (flooding to the other three ports would
  read 1200), and 483200 bits/s beside it says no frame changed size crossing the bridge;
* **that the statistics the relay and the spanning-tree entity register are reachable under the
  dispatch module's name.** Measured: they are child processes of the dispatch, so `Bridge.*` is
  named `<subnet>.<node>.eth_switch.Bridge.<statistic>`, which is where our own registration puts
  them too.

What it does **not** establish: anything that needs a *busy* bridge. The case is built so that the
relay is never busy when a frame arrives (the builder refuses the parameters otherwise), so the
output-port queues, `Switch Output Port.Queuing Delay (sec)`, `Buffer Usage` and
`Bridge.Traffic Dropped (packets)` are all untouched - and the first two are exactly what section 6
of this document lists as not implemented here. It also does not establish anything about the
spanning tree beyond "it has converged by 5 s": the case steps over the convergence transient
deliberately, and `Bridge.Traffic Filtered (packets)` is never written by either side at this
operating point (measured; `sim/docs/validation.md` section 6 has both exports).

### Confirmed by a capture of another module's case: the 576-bit minimum frame (2026-12-10)

`kMinFrameSize` = 512 bits, `kPreambleSize` = 64 and `kMinFrameTotal` = 576 - the minimum frame
*excludes* the preamble, and `pad_to_minimum` pads the payload until the frame reaches 576 bits in
total. That split was taken from the standard and not from a measurement. The
`udp-app-throughput` capture measured it on the reference side as a by-product:

* the video application's SETUP packet is 8 bytes of payload, so 8 (UDP) + 20 (IP) + 8 = 36 bytes
  and 36 * 8 + 208 = **496 bits** unpadded - under the minimum;
* its measured TPAL-to-TPAL delay over two 100 Mbit/s hops with 100 us of link delay each and one
  20 us router service time is **0.00023151999999993 s**, and
  `2 * (576/1e8 + 1e-4) + 1/50000 = 0.00023152`. An unpadded 496-bit frame would have given
  `2 * (496/1e8 + 1e-4) + 1/50000 = 0.00022992` and 512 bits (a minimum frame that swallowed the
  preamble) 0.00023024 - the first 1.6 us and the second 1.28 us away from the measurement, both
  ten orders of magnitude outside its own last digit.

So the reference also pads to 512 bits of frame and then prepends 64 bits of preamble, exactly as
this module does. It is a confirmation, not a disagreement, and it is recorded because the
alternative reading (preamble inside the minimum) is the common one and is wrong here.

### Issue E-V5 (FIXED 2026-12-10): `Ethcoax.Load` was an impulse here and is a held level there

This was the one real modelling difference the first comparison found. It never made the case fail
- it is invisible to every reduction the case uses - and it was written up rather than fixed at the
time, because fixing a model to make a comparison look better is the one thing this harness exists
to prevent. It was a defect of ours all the same, and it is now fixed; what follows is the original
write-up, with the fix and its scope at the end.

**What the reference does.** Measured in the raw sample series of
`seg.s0.mac.Ethcoax.Load (bits/sec)` (capture mode `"normal"`, so these are the writes themselves,
not a bucket grid):

    0                      Undefined
    0.10000000000000001    1000
    0.10012080000000001    0
    0.1100000000000...     1000
    0.11012080000000...    0
    ...

The rising edge is written when the MAC accepts the payload from the layer above; the falling edge
is written **120.8 us later**, which is `(1000 + 208)/1e7` - exactly the frame's transmission time -
and is the same instant at which that frame's `Ethcoax.Transmission Attempts` is written. So on the
reference side `Ethcoax.Load` is a *level*, held for as long as the frame occupies the medium.

**What we did.** `EthernetMac::write_load_stats` (`sim/modules/ethernet/src/mac.cpp`) wrote the
value and the 0 back to back at the accept instant, for all four `Load` statistics:

    op_stat_write (load_bitsec_, bits);
    op_stat_write (load_bitsec_, 0.0);

so our `Ethcoax.Load` was an *impulse* of zero width. `sim/docs/spec-ethernet-arp.md` section 5.3
specified it that way ("write 1.0 then 0.0", "size-of-payload then 0.0"), so the spec was wrong too,
not just the code - and the spec row says in its own header that the write sequence "matters
for OPNET's bucket/sum-time capture modes", which is exactly the sensitivity it then got wrong.

**Which reductions it changes, with the numbers at this operating point** (4 stations, 1000-bit
payloads every 10 ms, 10 Mbit/s, window [10, 100) s, so 9000 frames and 120.8 us of transmission
each):

| reduction of `s0.mac Ethcoax.Load (bits/sec)` | reference | ours | difference |
|---|---|---|---|
| `sum` | 9e6 | 9e6 | none - the same values are written, only at different times |
| `count` | 18000 | 18000 | none (after the window-edge rounding of `sim/docs/validation.md` section 6 - the raw text holds 17999) |
| `mean` | 500 | 500 | none - equally many 1000s and 0s either way |
| `sum-per-time` (what the case compares) | 100000 | 100000 | **none** |
| `time-average` | 1000 x 9000 x 120.8e-6 / 90 = **12.08** | **0** | 100 %, and it is the whole quantity |
| any bucket capture mode with `time average` | 12.08 | 0 | the same 100 % |

The case compares `sum-per-time`, which is why its verdict is `pass` and why that verdict is not
papering over anything: the two statistics really do carry the same values with the same multiplicity
in the same window. What they do not carry is the same *signal*, and the moment a case asks for a
time average - or reads a scalar the reference collected with a `time average` capture mode, which
is the default capture mode of the shipped probe files - the two sides disagree completely.

**Smallest reproduction.** One station and one frame. A single 1000-bit payload handed to a coax MAC
at 10 Mbit/s produces, on the reference side, two rows 120.8 us apart, and on ours two rows at the
same instant. No bus, no second station and no traffic pattern are needed; `test_bus.cpp` could
assert the 120.8 us gap directly from a one-frame scenario.

**What the capture did not measure, and what the installed model settles.** Only
`Load (bits/sec)` was probed, so the other three variants' shapes could not be read off the
capture. They are not a guess either: the installed coax MAC writes its `Load` rising edge (1.0,
1.0, size, size) at the instant the payload is accepted and its falling edge (0.0) in state
`FRM_END`, to the two **per-second** variants only. So `(packets/sec)` is a level exactly like
`(bits/sec)`, and `(packets)` and `(bits)` carry **one row per frame** with no terminating zero at
all - which is a second, smaller shape difference against what we used to write, and it is fixed
with the first. (The same reading settles the coax `Traffic Received`: the value on all four
variants and a 0.0 on the two per-second ones, so its cumulative pair is one row per frame too.
That is why the fix below touches six statistics and not two.)

**The non-coax MAC is now measured, and it is NOT affected** (`eth-switched-lan`, 2026-12-10).
`Ethernet.Load (bits/sec)` of the installed `ethernet_mac_v2` is an **impulse** on the reference
side exactly as it is on ours: the raw series of a station MAC offering 1000-bit payloads every
10 ms reads

    0                      Undefined
    5                      1000
    5                      0
    5.0099999999999998     1000
    5.0099999999999998     0

- the 1000 and the 0 at the same printed instant, 120.8 us before the end of the transmission
rather than at it. So this issue is specific to the **coax** MAC, which is a different process
model there (ours is one process model in two modes, so the fix has to be mode-dependent: write
the falling edge at the end of the transmission in bus mode and at the accept instant in
point-to-point mode). That halves the issue's scope and is the reason a second case was worth
building before fixing the first one.

#### The fix

`write_load_stats` is now mode-dependent, `write_load_falling_edge` writes the falling edge from
`frm_end_enter`, and `write_received_stats` follows the same split:

| statistic | rows per frame, coax | rows per frame, point-to-point / hub |
|---|---|---|
| `Load (bits/sec)`, `(packets/sec)` | 2: the value when the payload is accepted, 0 when that frame's transmission **completes** - one frame time later if it went out first try, longer if it deferred or collided | 2, both at the accept instant |
| `Load (bits)`, `(packets)` | **1**: the value when the payload is accepted | 2, both at the accept instant |
| `Traffic Received (bits/sec)`, `(packets/sec)` | 2, both at the reception instant | 3 on a decapsulating reception, 2 on a relayed one (E-V7) |
| `Traffic Received (bits)`, `(packets)` | **1**, at the reception instant | 2, both at the reception instant |

`FRM_END` is reached once per frame - after a successful transmission and after a frame the
16-attempt limit or a late collision discarded - so there is exactly one falling edge per rising
edge. Two consequences of putting the falling edge at *completion* rather than at
`accept + frame time`, both confirmed against the reference install (see the measurement below):
the interval varies with deference and backoff, and **the pairs interleave** - a frame's 0 can
land after the next frame's rising edge, because the MAC takes the next payload from its higher
layer while the current one is still queued or in flight. The two paths in `accept_from_llc` that drop a frame *after* the rising edge has been written
(an oversized payload, a failed queue insertion) close the level explicitly, because a level that
only ever rises would make every later time average meaningless.

**What the fix changes in a reduction, measured** (`test_stat_shape.cpp`, one station, one
1000-bit payload, 2 s run): the `sum` is 1000 either way, the `sum-per-time` the case compares is
unchanged to the last bit, and the `time-average` goes from 0 to `1000 x 120.8e-6 / 2` = 0.0604 -
the whole quantity, as the table above says. Nothing in `sim/validation` or `sim/modules/results`
reduces any of these six statistics with anything but `sum` or `sum-per-time`, both of which are
invariant: the three Ethernet cases compare `Load (bits/sec)` and `Traffic Received (bits/sec)`
with `sum` (`eth-coax-collisions`, `eth-coax-bus-csmacd`, `eth-switched-lan`), and the only other
reader in the tree is the isolation harness of `test_case_eth_coax_collisions.cpp`, which sums
`Ethcoax.Load (packets)` to count frames - a sum over one row per frame instead of two, with the
same answer. **No case's reduction had to change.**

#### The fix, measured against the reference install (2026-12-10)

The three shapes the original capture could not see were probed directly afterwards, on the same
two reference scenarios, seed 1, with the series exported unclipped at 17 digits. All three agree
with the fix as shipped:

| probed | measured | matches |
|---|---|---|
| coax `Load (packets)` | **one** row of 1.0 per frame, at the accept instant, no terminating zero, and nothing at `t = duration` | yes |
| coax `Load (packets/sec)` | 1.0 at the accept instant, 0.0 at the instant the frame's transmission **completes**: exactly 820.8 us for 123 of 172 frames and 847.2 us to 2.8159 ms for the other 49, which are the ones that deferred or collided. Pairs interleave. Nothing at `t = duration`, and a 2.9995 s run of the same scenario simply loses the last frame's 0.0 rather than flushing it | yes |
| station `Load (packets)` | **two** rows per frame, 1.0 then 0.0, at the same instant - the packet twin of the bits variant, and NOT the coax single-row shape | yes |

The middle row is the one that mattered: it rules out "accept plus one frame time" as the rule and
establishes completion, which is what `FRM_END` is. The third refutes a plausible guess - that the
cumulative `(packets)` variant is a single row everywhere - and confines that shape to the coax MAC.

**Also measured, and NOT a difference:** `Ethcoax.Traffic Received (bits/sec)` is an impulse on
both sides (the reference writes its 1000 and its 0 at the same timestamp, `0.10012105` twice), and
`Ethcoax.Transmission Attempts` is written at the end of transmission on both sides. So this is
specific to `Load`, not a general disagreement about how statistics are written. (The *non-coax*
MAC's `Ethernet.Traffic Received (bits/sec)` is an impulse on both sides too, but it does not carry
the same number of rows: issue **E-V7** below, found by `eth-switched-lan`.)

### Issue E-V7 (FIXED 2026-12-10): the station MAC's per-second `Traffic Received` was one zero short

Found by `eth-switched-lan`, in the same place E-V5 was found - the raw series rather than a
reduction - and it is a defect of ours against **our own spec**, not only against the reference.
Numbered E-V7 because the concurrent `eth-coax-collisions` case takes E-V6 on its own branch; if
the two land in either order the numbering is still unique.

**What the reference does.** Measured in the raw series of
`lan.s1.mac.Ethernet.Traffic Received (bits/sec)` (capture mode `"normal"`, one 1000-bit payload
received every 10 ms):

    0                      Undefined
    5.0002446000000003     1000
    5.0002446000000003     0
    5.0002446000000003     0
    5.0102446              1000
    5.0102446              0
    5.0102446              0

**three** rows per received frame, all at the same instant: the value and *two* zeros. Reading the
installed `ethernet_mac_v2` confirms the mechanism rather than leaving it as a guess: its shared
throughput-statistics helper writes the value and one terminating zero for all four
`Traffic Received` statistics, and the reception path then writes a **second** zero to the two
per-second ones only - its own comment says this is to make a sum-over-time reduction come out
right. The cumulative `(bits)` and `(packets)` therefore keep two rows per frame; the `(bits/sec)`
and `(packets/sec)` twins get three.

**What we did.** `EthernetMac` wrote the value and one zero to each of the four
(`sim/modules/ethernet/src/mac.cpp`, the reception path): two rows per frame, for all four.

`sim/docs/spec-ethernet-arp.md` section 5.3's statistic table already carried the rule - its
`Traffic Received` row ends with "Extra 0.0 written again to `(bits/sec)` and `(packets/sec)`" - so
unlike E-V5 the spec was right here and the implementation was what had drifted from it. That is
why this was an implementation defect and not a specification defect.

**Which reductions it changes** (`s1.mac`, window [10.0005, 100.0005) s, 9000 received frames,
seed 1; both sides' numbers measured, ours with `netlab-validate run-stats eth-switched-lan`):

| reduction of `s1.mac Ethernet.Traffic Received (bits/sec)` | reference | ours | difference |
|---|---|---|---|
| `sum` | 9e6 | 9e6 | none - the extra row is a zero |
| `sum-per-time` (what the case compares) | 100000 | 100000 | **none** |
| `count` | 27000 | 18000 | **1.5x** |
| `count-per-time` | 300 /s | 200 /s | **1.5x** |
| `mean` | 333.33333333333331 | 500 | **+50 % on ours**, because the divisor is 2 rows and not 3 |
| `time-average` | 0 | 0 | none - an impulse either way, on both sides |

So the case's verdict does not turn on it (`sum-per-time` is identical to the last bit), and a case
that reduced the same statistic with `mean` or `count` would have reported a 50 % disagreement.

**Scope, and what is not measured.** The probe list carries a probe for `(bits/sec)` only, so the
`(packets/sec)` twin is **not** measured; the shared mechanism above says it behaves the same way,
but that is a reading of their model and not a measurement, and the fix must not be applied to
`(bits)` / `(packets)`, which really do carry two rows on both sides. The bridge's own
`Bridge.Traffic Forwarded (packets/sec)` and `(bits/sec)` were captured in the same run and carry
**two** rows per frame on both sides (72000 in-window rows each, on both sides, for 36000 forwarded
frames), so this is specific to the station MAC's reception path and not a general rule about their
per-second statistics.

The same series also carries a second, independent shape difference that is **not** part of this
issue: a terminal pair of zeros at exactly `t = duration`, which their station and switch-port MAC
rate vectors write and ours do not (issue **E-V8** below). It is outside the half-open measurement
window, so no reduction this case uses can see it, but it is not inert for `last`. The two issues
together account for every row of difference between the two sides in this capture, with nothing
left over.

**Smallest reproduction.** One station receiving one frame: the reference writes three rows and we
write two. No switch, no second pair and no traffic pattern are needed.

#### The fix, and the one thing the spec row did not say

`write_received_stats` now takes the decapsulation flag the reception path already computes and
writes the third row only when the frame was decapsulated. That condition is **not** in the spec
row, and it is where the fix could have gone wrong: in the installed station MAC the extra pair of
zeros sits inside the decapsulation branch, beside the end-to-end delay write, and not in the
shared update helper - so a switch port that relays a data frame without decapsulating writes
**two** rows and a station (or a port handing a BPDU or an LACPDU up) writes **three**. The spec
row's unconditional wording would have given a switch port three as well, which is a shape
difference we would have introduced while fixing another one. Section 5.3 of the spec now carries
the condition, and `test_stat_shape.cpp` has a case for each side of it.

Measured on the reference install, 2026-12-10, on the `(packets/sec)` twin the original capture
did not probe: **three rows per received frame, 1.0 then 0.0 then 0.0, all at the same instant** -
101 triples, none malformed. The row count and the shape are exactly the fix's.

Three rows per frame on `(bits/sec)` and `(packets/sec)`, two on `(bits)` and `(packets)`, all at
the same instant - the statistic is an impulse on both sides, and only its row count differed. The
`sum` and `sum-per-time` the cases use are unchanged to the last bit (the extra row is a zero);
`count` goes from 18000 to 27000 and `mean` from 500 to 333.33 on the measurement in the table
above, which is where the reference already was.

### Issue E-V8 (FIXED 2026-12-10): their MAC rate vectors end with a pair of zeros at `t = duration`

Found by re-reading the `eth-switched-lan` capture as a series, which is the third time that
reading has produced an issue (E-V5, E-V7, this one). It is the smallest of the three and it is
inert for every reduction either Ethernet case uses - which is exactly why it has to be written
down, because the next case to use `last` or `time-average` on one of these statistics would read
it as a model difference.

**What is measured.** In every one of the ten `eth-switched-lan` runs (duration 100.0005 s), the
three station/switch-port MAC rate vectors end with **two rows of value 0 at exactly
`t = duration`**, before the `Vector end` terminator:

    100.00000000001431     1000      <- the last real write
    100.00000000001431     0
    100.0005               0         <- these two
    100.0005               0
    100.0005               Vector end

and the other three captured vectors do **not**:

| captured vector | rows at `t = duration` | value rows, theirs | ours | difference |
|---|---|---|---|---|
| `lan.s0.mac.Ethernet.Load (bits/sec)` | 2, both 0 | 19004 | 19002 | +2 |
| `lan.s1.mac.Ethernet.Traffic Received (bits/sec)` | 2, both 0 | 28505 | 19002 | +9503 |
| `lan.sw.mac_1.Ethernet.Load (bits/sec)` | 2, both 0 | 19008 | 19006 | +2 |
| `(global) Ethernet.Delay (sec)` | none | 38001 | 38001 | 0 |
| `lan.sw.eth_switch.Bridge.Traffic Forwarded (packets/sec)` | none | 76010 | 76010 | 0 |
| `lan.sw.eth_switch.Bridge.Traffic Forwarded (bits/sec)` | none | 76010 | 76010 | 0 |

("value rows" excludes the one `Undefined` row at t = 0 that five of their six vectors carry and
ours never does, and the `Vector end` terminator. On that count the whole difference on the three
MAC vectors is this pair, except for `s1.mac`, whose +9503 is 9501 received frames x the extra row
of E-V7 plus this pair - so the two issues together account for every row of difference in the
capture, with nothing left over.)

**The opening row is now ours too (2026-12-12).** The sentence above - "the one `Undefined` row at
t = 0 that five of their six vectors carry and ours never does" - was the other half of this family,
and it was left open on purpose because one capture could not settle the rule. It was measured on
2026-12-12 and implemented; `sim/docs/validation.md` section 22 has the rule, the evidence (840
staged vectors, 740 attached, every one of them opening at `t = 0`, and 100 global, none of them) and
the mechanism. The five vectors above that are a MAC's or a bridge's own local statistic now open
with one row at `t = 0` carrying no value, and the sixth, `(global) Ethernet.Delay (sec)`, still
opens with nothing - which is the half of the rule that is as much a decision as the other. On the
counts in the table that is +1 row on each of the five and +0 on the global one, none of them a
sample and none of them inside the half-open window.

**Why it is inert here.** Our measurement window is half-open at the top
(`sim/docs/validation.md` section 1), so a row at exactly `duration` is excluded, and the in-window
row counts then agree exactly on five of the six: 36000/36000, 18000/18000, 18000/18000,
72000/72000, 72000/72000, the sixth being E-V7's 27000 against 18000. No reduction this case
declares can see the pair.

**Where it is not inert.** `last` and `time-average` are about the level of the signal at the
closing instant rather than about the sample set, and section 1 of `sim/docs/validation.md` says
they do look at a sample sitting exactly on `duration`. A future case that reduces one of these
statistics with `last` over a window ending at the run length would compare their flush value (0)
against our real last write, and a `time-average` whose window ends there would carry a different
closing level. Both would be our defect, not theirs.

**Scope: this is NOT a general rule about their per-second statistics,** and the limit is measured
rather than assumed:

* the two `Bridge.Traffic Forwarded` rate vectors, captured in the same runs, have no such pair;
* `seg.s0.mac.Ethcoax.Load (bits/sec)` and `seg.s1.mac.Ethcoax.Traffic Received (bits/sec)` in the
  `eth-coax-bus-csmacd` capture have none either: their last rows are `99.990120800014253  0` and
  `99.990121050014253  0`, then `100  Vector end`.

**Which of the two candidate causes it is, measured.** The pair could have been a property of the
statistic (the non-coax MAC's) or of the run geometry (a 100 s run whose last write falls a few
hundred microseconds before the end). Two 10 s runs of the same scenario, one VM batch, settle it -
the whole mechanism is the statistic:

| run | last real write | rows at `t = duration` |
|---|---|---|
| `-duration 10.000500`, `s0.mac Ethernet.Load (bits/sec)` | `9.9999999999998934` | **2, both 0** at 10.0005 |
| `-duration 10.000000`, the same vector | `9.9999999999998934` | **2, both 0** at 10 |
| `-duration 10.000500`, `s1.mac Ethernet.Traffic Received (bits/sec)` | `10.000244599999894` | **2, both 0** at 10.0005 |
| `-duration 10.000500`, `sw.eth_switch Bridge.Traffic Forwarded (packets/sec)` | `10.000123299999894` | **none** |

So it is an end-of-run flush written by the station/port MAC model to its own per-second
`Ethernet.*` statistics, in a 10 s run exactly as in a 100 s one, whether or not the run length
falls on a write instant - and not by the bridge's dispatch, nor by the coax MAC. It must still not
be assumed for a statistic that has not been captured: what is measured is these three vectors and
these three only.

**Smallest reproduction.** The 10 s run above, one conversion: `-duration 10` on the switched
scenario, export `...s0.mac.Ethernet.Load (bits/sec)`, and the series ends `9.9999999999998934
1000 / 9.9999999999998934 0 / 10 0 / 10 0 / 10 Vector end` against our last row at t = 100's
equivalent write. No 100 s run, no second pair of stations and no measurement window are needed;
one station transmitting would do, which is a node model this capture did not build.

#### The fix, and the 1.0 nobody had measured

`ethernet_mac_v2` now takes the endsim interrupt and `EthernetMac::flush_endsim_stats` closes both
rate groups at `t = duration`, once per run, for a connected non-coax MAC and for nothing else -
not the bridge's dispatch and not the coax MAC, which measurably do not do it.

What the flush writes is **not** two zeros per statistic, and this is the part the capture could not
see. Reading the installed model shows the flush is one more call of the same shared update helper
per group, with an empty packet and a size of 0 - so it writes the *ordinary* pattern:

| statistic | flushed at `t = duration` |
|---|---|
| `Load (bits)`, `(bits/sec)`, `Traffic Received (bits)`, `(bits/sec)` | **0.0 then 0.0** |
| `Load (packets)`, `(packets/sec)`, `Traffic Received (packets)`, `(packets/sec)` | **1.0 then 0.0** |

The four bit-counting variants are exactly the "two rows of value 0" the `eth-switched-lan` capture
measured, so the measurement and the mechanism agree where they overlap. **The phantom 1.0 was then
probed directly and is confirmed** (2026-12-10, same scenario, seed 1): `Ethernet.Load
(packets/sec)` and `(packets)` both end `1` then `0` at exactly `t = duration`, at three different
offsets from the generator grid over runs of 6.0005 s, 6.503 s and 6 s - so it is a flush and not a
frame. `Traffic Received (packets/sec)` ends with **two** rows there, not the three a real reception
writes, which is the same thing said from the other side: the flush runs the shared helper and the
third row belongs to the decapsulation branch. And `Ethcoax.Load (packets)` / `(packets/sec)` have
**nothing** at `t = duration`, which is the measurement that keeps the flush off the coax MAC. So
the flush carries a phantom **packet count of one** per MAC per group. That is a wart of the reference's, not of ours, and we reproduce it because this is a
1:1 rebuild; it is called out here because a reader who sums a packet count over a window that
*includes* `duration` would otherwise be one packet out and blame the generator.

**It cannot reach a compared number, and that is now a test rather than an argument.** Every
measurement window in `sim/validation` is half-open at the top (`sim/docs/validation.md` section 1),
so a row at exactly `duration` is excluded;
`test_stat_shape.cpp` asserts both halves of that - the flush rows are at `duration`, and the sum
over `[0, duration)` of `Load (packets)` is the one packet the station really offered. Two of the
module's own tests did sum over the whole run and moved by exactly this 1.0, and both now sum over
the half-open window instead, which is the same physical claim.

Where the flush IS visible, and that is the point of it: `last` and `time-average` over a window
ending at the run length now read the level the signal really has there, zero, instead of the value
of the last real write.

#### The other half of E-V8 is now a rule, and it is not the MAC's (measured 2026-12-12)

E-V8 was written up as two observations: the pair of zeros at `t = duration`, fixed above, and -
left open in a parenthesis - "the one `Undefined` row at t = 0 that five of their six vectors carry
and ours never does". The second one is not an Ethernet behaviour at all. It is a property of the
reference's output vectors, it affects every statistic in every module, and
`sim/docs/validation.md` **section 21** is its measurement and its rule:

> every vector of a statistic attached to an OBJECT opens with exactly one row at `t = 0`, carrying
> the statistic's value then or the word `Undefined` when it has none; a GLOBAL statistic's vector
> has no opening row.

That is why the one vector of this capture without the row is the global `Ethernet.Delay (sec)` and
the five with it are the local ones. The sixth vector of the capture answered a question nobody had
asked: the local `Ethernet.Delay (sec)` of a station MAC, exported for the first time on
2026-12-12, opens with `0  Undefined` like every other local statistic and has **nothing** at
`t = duration`. That is the independent confirmation the flush above was missing - the flush is
`flush_endsim_stats`' two rate groups and not "whatever this module registers", which is what the
fix assumed and what no measurement had yet separated.

### A capture-boundary artifact, measured so it is not mistaken for a model difference

In the 100 s coax runs the reference's last `Ethcoax.Load` sample is at t = 99.99 and ours at
t = 100.0 exactly, which looks like our generator firing one extra time. It is not. Re-run with
`-duration 100.01` and the reference's generator does fire at `100.00000000001425`; in the 100 s
run the probe records no sample at exactly t = duration. Either way it is outside the half-open
measurement window `[warmup, duration)` and cannot reach a compared number. Worth knowing because
the first reading of it was "their generator stops early", which would have been a real difference
if true.

The *explanation* first offered for it - that the instant `t = duration` carries the `Vector end`
terminator and so cannot also carry a sample - is **wrong**, and the `eth-switched-lan` capture is
what disproves it: there three vectors carry two samples at exactly `t = duration` and the
terminator at the same instant (issue **E-V8**). The observation above stands; only its mechanism
was a guess, and it is withdrawn.

### Issue E-V1 (closed 2026-12-10): no shipped scenario is a comparable Ethernet scenario - so one was written

The search result that produced this issue still stands and is worth keeping, because it is the
justification for building a scenario at all. Measured over the 398 `<project>-<scenario>.nt.m`
files of the installed `example_networks` directory:

| search | files |
|---|---|
| `ethcoax_station` | 0 |
| `bursty_source` | 0 |
| `ethcoax` (any coax node model) | 2 (the shared-coax LAN, and a VLAN scenario) |
| `Eth_Coax` (the coax bus link model) | 0 |
| `ethernet_station` | 8 |
| `ethernet_station_adv` | 8 (the same eight) |
| `eth.*_station` (regex) | 11 |
| raw `Traffic Generation Parameters` | 35 |

None of the 35 raw-generator scenarios is on a coaxial bus, and the one scenario that drives coax
station models drives them from the application/profile framework. The eight `ethernet_station`
scenarios sit on 10BaseT links into hubs and switches: a different MAC, a different statistic group
(`Ethernet.*`, not `Ethcoax.*`) and no tap geometry. A hub-based `ethernet_station` scenario stays
a *different* candidate case for later, once this module has a hub model worth comparing.

What closed the issue is that the scenario did not have to be clicked together. `op_mkema`
compiles External Model Access programs and a C compiler is installed, so the scenario is a
program: `nlcoax.em.c`, outside this repository with the reference tooling, writes both the network
model and its probe list into the simulator's model directory. The recipe is in
`sim/docs/validation.md` section 13 and in the case's `opnet_note`; it is parameterised, so the
loaded operating point (lower `interval_s`) is now one command away rather than another GUI
session.

### Issue E-V6 (FIXED 2026-12-10, one residual left open): two stations that DEFER to the same frame used not to collide

Found by `eth-coax-collisions`, the loaded coaxial case (2026-12-10). It was the first disagreement
with the reference simulator that **changed a compared number**, and it was large: at the two
operating points the case measures, our stations collided **6.7 and 6.4 times less often** than the
reference's, and at the loaded point our mean frame delay was **2.6 times smaller**. The cause was a
rule our deference process got wrong at a single instant; it is fixed, the case's five failures are
gone, and one residual - the loaded-point frame delay, now 10.3 % apart instead of 2.6x - is left
open below with its own write-up.

It was also **bounded before it was fixed**: `aloha-bus-collisions` ran the same bus medium with no
deference process in the path at all and agreed with the reference simulator on the collision rate
to 0.07 % at three offered loads (see "Independent reading" below). That is what put the defect in
deference and nowhere else, and it is where the fix went.

#### What was measured, before the fix

Twenty paired seeds on each side, window [5, 30) s, six stations per segment, 1000-byte payloads,
one 10 Mbit/s coaxial segment per operating point. Reference numbers from
`sim/validation/reference/eth-coax-collisions/opnet.ref`. The "after" column of the same table is
further down, under *What the loaded case says now*:

| quantity (probed station) | offered load | reference | ours | ours / reference |
|---|---|---|---|---|
| collisions in the window | 29.7 % | 221.75 | 33.15 | **0.149** |
| collisions in the window | 69.2 % | 3753.75 | 582.1 | **0.155** |
| transmission attempts per frame | 29.7 % | 1.1469 | 1.0222 | 0.98 of the 1.0 floor, i.e. 15 % of the excess |
| transmission attempts per frame | 69.2 % | 2.0822 | 1.1678 | 16 % of the excess over 1 |
| mean frame delay | 29.7 % | 1.00551 ms | 0.99360 ms | 0.988 |
| mean frame delay | 69.2 % | 4.5054 ms | 1.7000 ms | **0.377** |
| offered payload in the window | 29.7 % | 11.964 Mbit | 11.933 Mbit | 0.997 |
| offered payload in the window | 69.2 % | 27.731 Mbit | 27.759 Mbit | 1.001 |
| carried payload in the window | 29.7 % | 11.971 Mbit | 12.005 Mbit | 1.003 |
| carried payload in the window | 69.2 % | 27.888 Mbit | 27.944 Mbit | 1.002 |

The last four rows are the control and they agree: the two simulators are offered and carry the
same traffic to within a fifth of a percent. So the difference is not in the generators, not in the
frame geometry and not in the medium's capacity - it is in the contention machinery itself.

Note the shape of the delay difference. At 29.7 % the two agree to 1.2 %, because at a light load
almost every frame finds the medium free and the delay is nearly the frame time. At 69.2 % they
differ by a factor of 2.6, because that is where deference, collision and backoff decide the
answer. A single light operating point would have shown nothing; this is the argument for a case
that sweeps.

#### Isolating it

**The table below is the defect, as it was.** All three geometries now read 1.64; the same tests
assert that, and the two that used to read 0 are the ones that fail loudly if it ever comes back.

Three scenarios, each three stations on one segment with a constant 10 ms interarrival, run for
200 periods. s0 fires first; the other two fire 400 us later, in the middle of s0's 820.8 us
frame, so both of them find the medium busy, both defer, and both are released one interframe gap
after it goes free. The only difference between the three is where the taps are.
(`sim/modules/validate/tests/test_case_eth_coax_collisions.cpp`, tag `[isolation]`.)

| geometry | before the fix | after |
|---|---|---|
| the two deferring stations EQUIDISTANT from the transmitter (taps 0 and 2, transmitter at tap 1, 150 ns each way) | **1.677** | 1.60 |
| the three taps at the SAME place (zero propagation) | **0** | 1.60 |
| transmitter at tap 0, deferring stations at taps 1 and 2, so the nearer one lies BETWEEN the other two | **0** | 1.60 |

1.677 is right: when exactly two stations start at the same instant they collide, each backs off by
`uniform{0 .. 2^k - 1}` slots after its k-th attempt, and they collide again exactly when they draw
the same number, so the expected number of collisions one of them records per forced event is
`1 + 1/2 + (1/2)(1/4) + (1/2)(1/4)(1/8) + ... = 1.6416`. A separate check in the same file shows
that two stations whose *generators* fire at the same instant also collide 1.64 times per frame.

So the MAC's collision detection, the jam, the backoff window and the retransmission counter were
all correct. What was wrong was narrower than any of them.

#### The cause

A deferring station is released by its own deference-off self interrupt, one interframe gap after
the carrier left its tap. When the other station's carrier reaches that tap at **exactly** the
instant the deference expires, the two events carry the same simulation time and our event order -
`(time, priority, source module, sequence)` - decides which wins. Every one of these modules runs
at priority 0, so the tie fell through to the source module, and the medium is created before any
station: the carrier won, the deference process cleared its own pending release, the station
deferred again, and the collision never happened.

**It is the tie and nothing else. Corrected 2026-12-10 by the independent audit of the case**: an
earlier wording of this issue said the carrier was signalled "with no propagation delay", and that
is false. `BusMedium` schedules each tap's carrier-on and carrier-off boundary at `now + |tap
offset difference|`, so carrier sense really is delayed by the tap-to-tap distance; what has no
delay is the statistic wire from the medium to the deference process once the carrier has already
arrived at that tap, which is correct, because a tap's own carrier state cannot lag itself. Both
halves are now measured rather than asserted, in
`sim/modules/validate/tests/test_case_eth_coax_collisions.cpp`:

* *the medium delays carrier sense by the tap-to-tap distance* - two stations 20 us of cable apart,
  the second firing 10 us into the first one's frame, collide on almost every period; the same
  scenario with both taps in the same place never collides, because then the carrier IS there the
  moment it is emitted. A model that signalled instantly would show zero collisions in both;
* *the suppressed station defers through the whole frame it should have collided with* - in the
  three-station "between" geometry the suppressed station's deference intervals were exactly
  `2F + 2g = 1660.8 us` once per period, not the `F + g = 830.4 us` a correct release gives. So it
  did sense the second carrier, at the tie instant, and deferred a second time. "It never senses
  the carrier" would have produced the same zero collisions and a different interval, and that
  reading is what this test ruled out. It is kept, inverted: the long interval must not occur, the
  `F + g` one must, and the collision must be recorded.

Two geometries reached that tie, and neither is exotic:

* **the taps are at the same place** - zero distance, so the carrier is there the moment it is
  emitted;
* **the earlier-released station lies between the transmitter and the later one**. On a line this is
  exact arithmetic rather than a coincidence: if Z transmits and X and Y defer with X nearer, then X
  is released `d(Z,X) + IFS` after the frame ends and its carrier reaches Y `d(X,Y)` later, while Y
  is released at `d(Z,Y) + IFS`. The two instants are equal precisely when
  `d(Z,Y) = d(Z,X) + d(X,Y)`, which on a line is every pair on the same side of Z.

With six taps in a line that is a large share of the deferring pairs, and the share was countable.
This count is what made the magnitude a prediction rather than an observation, and it is the
strongest reason to believe the fix addressed the cause and not a symptom:
Take the probed station, tap 2 of six: for each transmitter Z and each other deferring station X,
tap 2 collides with X only if Z lies strictly between them or if the two are equidistant from Z.
Enumerating the 5 x 4 = 20 (Z, X) pairs gives 4 that collide - Z = 1 with X = 0, Z = 3 with
X = 4 or 5, Z = 4 with X = 5 - so **our model can collide on 20 % of the deferring pairs a correct
one would.** Against the capture:

| offered load | reference collisions per offered frame | 20 % of it | ours, measured |
|---|---|---|---|
| 29.7 % | 0.147 | 0.029 | **0.022** |
| 69.2 % | 1.082 | 0.216 | **0.168** |

One geometric mechanism, counted from the tap positions alone, predicts the whole factor
at both operating points to within 1.3x - and it predicts it from ABOVE, which is the right
direction for a count that assumes exactly two deferring stations when three or more sometimes
defer together. It also puts the reference's own rate where first principles put it: at the light
point a frame finds the medium busy with probability about 0.297, another of the five stations
arrives during that frame with probability `1 - (1 - 820.8 us / 16.8 ms)^5 = 0.222`, and a forced
two-station event costs 1.64 collisions, which gives 0.108 collisions per frame against the 0.147
measured on the reference side and the 0.022 measured on ours. So the reference is in the right
place for a 1-persistent CSMA/CD segment and we are a factor of five to seven below it, for the
reason above.

#### What 802.3 requires at that instant, and the clause that says it

IEEE 802.3 clause **4.2.3.2.1 "Deference"** is the authority, and it does not leave the instant
undecided. A half-duplex MAC that has a frame waiting and sees carrierSense deasserted times one
`interFrameSpacing`, in **two parts** declared in clause **4.2.7.2 "Transmit state variables"** as
`interFrameSpacingPart1` and `interFrameSpacingPart2`:

* a carrier appearing during **Part 1** is deferred to: the gap is abandoned and timed again from
  the instant the medium next goes idle;
* a carrier appearing during **Part 2** is **not** deferred to. Clause 4.2.3.2.1 a) says so in its
  own body text: *"If, at the end of the interFrameSpacing, a frame is waiting to be transmitted,
  transmission is initiated independent of the value of carrierSense."*

The instant the gap expires is the last instant of Part 2. **A station whose deference expires at
the very instant a carrier reaches its tap therefore transmits, and the resulting collision is the
correct outcome**, to be handled by collision detection, the jam and the backoff (clauses 4.2.3.2.3
to 4.2.3.2.5) - not avoided. That is the physical case too: two stations have each waited out the
gap and each begins driving the segment; a real 10Base2 segment collides there.

Part 1's **length is not fixed by the standard**. Clause 4.2.7.2 puts it "in the range of 0 to 2/3
of interFrameSpacing", and the 2/3 figure comes from a NOTE describing the carrier reset as a
*recommended optional* measure for robustness against a gap shrunk by repeater variability - not
from the normative requirement, which is the sentence quoted above. **Zero is explicitly inside the
allowed range**, and zero is what the studied installation's deference process effectively uses: it
switches both of its statistic-wire interrupts off for the whole gap and then takes the release on
a waiting frame whatever carrier sense says. So we make it an attribute of `eth_defer_v2`,
`interframe spacing part1`, in bit times, range-checked against `0 .. 64` at initialisation, and
default it to **0**. Both ends of the range are tested; the default is the shipped behaviour.

#### The fix

`DeferProcess` (`sim/modules/ethernet/src/bus.cpp`) now remembers that a gap is open and when its
Part 2 begins. A carrier-on statistic interrupt inside Part 2 returns without touching the pending
release; inside Part 1 it cancels the release and re-asserts deference as before.

**It is a model rule, not an event-priority convention, and that is deliberate.** Nothing in it
depends on which of the two same-timestamp events is delivered first:

* carrier first, release second - the carrier is inside Part 2, so the release stays pending and
  fires;
* release first, carrier second - the release has already fired; the carrier then finds no gap open
  and only re-asserts the deference level.

Both orders end in the same state, so the kernel's event key is untouched and the determinism
contract is unaffected. Changing the tie-break globally would have been the wrong tool: the event
key's source-module term is what makes every statistic wire, every stream and every forced
interrupt in the tree reproducible, and a priority convention that let timers beat signals would
have reordered the hub's collision signalling, the bridge's relay path and every statwire-driven
process in `sim/modules/process` along with this one.

#### Two latent defects the fix exposed, and why they belong to it

Releasing a station into a live carrier is new behaviour, and it immediately broke two tests that
had been passing for the wrong reason. Both were real:

1. **The deference level went stale.** Carrier sense is a *level*, and the release above is now
   taken with the carrier on. Our deference statistic stayed at 0 for the rest of that busy period,
   because the medium produces no second rising edge while it stays busy - so a station whose
   **backoff** expired during that period read "medium free" and transmitted into an ongoing frame.
   802.3 clause 4.2.3.2.1 requires it to defer. `DeferProcess` now re-reads carrier sense
   immediately after the release and re-asserts the level if it is still on; the MAC has already
   been released by the preceding write, so this cannot take the transmission away from it.
2. **A station that STARTS transmitting into a tap already in collision never detected it.** The
   per-tap collision statistic is a level too, so the rising edge only reaches the stations that
   were already transmitting when the overlap began. A third station joining an existing collision
   got no edge, missed collision detection entirely, and drove a full frame on top of the others -
   in effect an infinitely-late collision. `EthernetMac::tx_start_enter` now raises a collision
   self interrupt when the tap is already in collision as it starts, and `c_coll_det_high` accepts
   it.

The first of these is why a saturated four-station segment delivered 20 of its 80 frames while
the fix was half done; with both, it delivers all 80 again, now with collisions on roughly every
other frame instead of one or two in the whole run.

What did NOT change, and is worth saying because it is the other half of the rule: a station whose
frame arrives while the medium is **already** busy still defers. It is not timing a gap at all, so
Part 2 never comes into it - `test_bus.cpp` has that case to the picosecond on either side of the
instant the carrier becomes audible, and it was untouched by this work.

#### The tests that prove it, at three levels

All in `sim/modules/ethernet/tests/test_deference.cpp` unless said otherwise.

**1. The rule itself, against a synthetic carrier source.** No bus geometry can place a carrier
edge at an arbitrary point inside a station's gap - see the exact arithmetic above, which puts
every edge at the gap's end - so the rule is tested against a one-process test model that writes a
carrier level at instants an attribute names, wired into a bare `DeferProcess`:

* *802.3 4.2.3.2.1: a carrier inside Part 1 of the interframe gap is deferred to* - with Part 1 at
  the standard's maximum of 64 bit times, a carrier 2 us into the gap suppresses the release
  entirely, and the picosecond on either side of the Part 1 / Part 2 boundary is checked;
* *802.3 4.2.3.2.1: a carrier inside Part 2 is NOT deferred to* - the release lands at exactly the
  gap's end for carriers at 6.4, 8 and 9.6 us;
* *802.3 4.2.7.2: Part 1 is a parameter, it is 0 by default, and its range is checked* - at the
  default the whole gap is non-deferring; 65 bit times ends the simulation with a diagnostic;
* *the deference level tells the truth again as soon as it is released into a carrier* - the four
  rows of latent defect 1 above, against a three-row idle control.

**2. The geometry, with every instant computed by hand.**

* *three stations on a line: both deferring stations transmit and collide* - the two deferring
  stations' first transmissions are asserted to the picosecond at `end + d + gap` and
  `end + 2d + gap`, the transmitter records no collision, both deferring stations record at least
  one, and all three frames are delivered;
* *co-located taps: two stations deferring to the same frame start together and collide*;
* *a station that starts transmitting into a tap already in collision detects it* - four stations
  1 us apart, all three deferring ones collide, and all four frames are delivered (latent
  defect 2).

**3. The attempt distribution, and the loaded segment.**

* *forced collisions: the attempt distribution matches the truncated binary backoff* - 400 forced
  two-station events. Every frame costs at least two attempts; the mean is 2.6416 +/- 0.25
  (`1 + 1.6416`); the fraction separating on the first retry is 1/2 +/- 0.08; P(more than 8
  attempts) < 0.05; the collisions per frame are 1.6416 +/- 0.25; and `collisions / frames` equals
  `mean attempts - 1` to 1e-9, which is the identity the audit used to pair the two statistics;
* the three `[isolation]` geometries in `sim/modules/validate/tests/test_case_eth_coax_collisions.cpp`
  now agree with each other at 1.6416 collisions per frame, where two of the three used to record
  zero. The audit's deference-interval test is kept and inverted: the `2F + 2g` interval must no
  longer occur, the `F + g` one must, and the collision must be recorded;
* the loaded case itself, below.

#### What the loaded case says now

`netlab-validate run eth-coax-collisions`, 20 paired seeds, window [5, 30) s - the same command,
the same reference file and the same bands as the measurement at the top of this issue:

| quantity (probed station) | offered load | reference | before | after | band |
|---|---|---|---|---|---|
| collisions in the window | 29.7 % | 221.75 | 33.15 (**-85.1 %**) | **217.2 (-2.05 %)** | 7.63 % |
| collisions in the window | 69.2 % | 3753.75 | 582.1 (**-84.5 %**) | **3682.5 (-1.90 %)** | 3.25 % |
| transmission attempts per frame | 29.7 % | 1.14691 | 1.02221 (**-10.9 %**) | **1.14564 (-0.11 %)** | 0.945 % |
| transmission attempts per frame | 69.2 % | 2.08218 | 1.16784 (**-43.9 %**) | **2.06112 (-1.01 %)** | 1.30 % |
| mean frame delay | 29.7 % | 1.00551 ms | 0.993598 ms (-1.19 %) | **1.00870 ms (+0.32 %)** | 1.28 % |
| mean frame delay | 69.2 % | 4.5054 ms | 1.70002 ms (**-62.3 %**) | **4.03982 ms (-10.3 %)** | 10.7 % |

`summary: 4 pass, 5 fail, 1 inconclusive` became `summary: 6 pass, 0 fail, 4 inconclusive`. The
four offered- and carried-traffic controls still pass and are unmoved to the digit, which is the
check that the fix did not buy its collisions by changing the traffic. The light-load frame delay
went from the case's one `inconclusive` to a `pass`. Nothing fails.

**Part 1's length does not matter on this scenario, and that is a measurement rather than an
argument.** The whole 20-seed case was run twice, once with `interFrameSpacingPart1` at 0 bit
times and once at 64, the two ends of the range 802.3 allows, and the two reports are
**byte-identical**. That is the geometric claim above, confirmed from the other end: on a line of
taps every carrier that can reach a station at a decisive instant reaches it at the *end* of the
gap, never inside Part 1, so the parameter is unobservable here. It is still a parameter, because
the standard says it is one and because a scenario with a different topology could see it.

#### What is still open: the loaded frame delay, about a tenth low

Four comparisons now read `inconclusive` - neither equivalence nor a difference established at
twenty seeds. Three of them are thin: the two collision counts are 2.05 % and 1.90 % low against
bands of 7.63 % and 3.25 %, so the point estimates are comfortably inside, and the loaded attempts
per frame are 1.01 % low against 1.30 %. Their difference tests do not reject (p = 0.57, 0.13) or
only just do (p = 0.051); their equivalence tests do not establish equivalence either
(p = 0.064, 0.14, 0.28). More seeds would settle them in one direction or the other, and the three
are not independent of each other: the collision count is the frames offered times the excess of
the attempts per frame over 1, on both sides (section 10.1 of the case notes).

The fourth is a real residual. **Our mean frame delay at 69.2 % offered load is 4.03982 ms against
the reference's 4.5054 ms, 10.3 % low**, with the difference test rejecting at p = 0.046 and the
band at 10.69 % only barely covering it. The direction is informative: we now collide at the
reference's rate but we deliver a frame slightly sooner, so the remaining difference is in **how
long a frame waits**, not in how often it collides. The candidates, in the order worth testing:

* the **backoff slot** we draw against and the instant we start counting it. A half-slot
  systematic difference over about one collision per frame would be of this size;
* **queueing at the MAC's own subqueue**: the delay statistic is written per frame from the instant
  the payload was accepted, so it carries the queue wait, and the queue is where a 10 % difference
  can hide without touching the collision count at all;
* the **jam** and the instant a station is free to retry after one - our `TX_ABORT` to `BACKOFF`
  path against the standard's `jamSize` and the collision-detect delay.

`Ethcoax.Deference Time (sec)` is the statistic that would separate the first from the second, and
both sides register it; adding it to the case is the next thing to do, and it is what section 10.7
of the case notes already asked for before any of this was fixed.

#### The deference model was taken to the reference's seven states, and the residual did NOT close (2026-12-17)

The deference process was the leading suspect for the residual above, and it was two states where
the reference's is seven: the model could not see the MAC's frame-waiting wire at all, so its
release at the end of an interframe gap was unconditional where the reference's is a decision. It
now has the reference's seven states and both of its input wires ("The coax deference process" in
section 2 has the whole machine, the three differences that remain and why each is there), the
MAC's `Ethcoax.Frame Waiting` means what the reference means by it, and
`Ethcoax.Deference Time (sec)` is a running total as the reference's is.

**That did not close the gap.** `netlab-validate run eth-coax-collisions`, the same 20 seeds, the
same window and the same reference file, development build (GCC 15, Debug, ASan+UBSan):

| quantity (probed station) | offered load | reference | two states | seven states | band |
|---|---|---|---|---|---|
| collisions in the window | 29.7 % | 220.75 | 217.2 (-1.61 %) | 209.75 (-4.98 %) | 7.63 % |
| collisions in the window | 69.2 % | 3752.75 | 3682.5 (-1.87 %) | 3651.45 (-2.70 %) | 3.25 % |
| transmission attempts per frame | 29.7 % | 1.14691 | 1.14564 (-0.11 %) | 1.14056 (-0.55 %) | 0.945 % |
| transmission attempts per frame | 69.2 % | 2.08218 | 2.06112 (-1.01 %) | 2.05939 (-1.09 %) | 1.30 % |
| mean frame delay | 29.7 % | 1.00551 ms | 1.00870 ms (+0.32 %) | 1.00425 ms (-0.13 %) | 1.28 % |
| **mean frame delay** | **69.2 %** | **4.5054 ms** | **4.03982 ms (-10.33 %)** | **3.95900 ms (-12.13 %)** | **10.69 %** |

`summary: 6 pass, 0 fail, 4 inconclusive` became `summary: 4 pass, 0 fail, 6 inconclusive`, and the
ctest gate's pinned line moved with it.

**The right reading of -12.13 % against -10.33 % is "unchanged", not "worse".** At twenty seeds our
loaded delay has a standard deviation of 0.71 to 1.01 ms on a mean near 4 ms, so the standard error
of the mean is about 5 % and the two 95 % confidence intervals - [3.706, 4.373] ms and
[3.486, 4.432] ms - each contain the other's point estimate. The case cannot separate a
1.8-percentage-point move from zero, which is itself a finding: all three candidates listed above
are of that size, so **this case at twenty seeds cannot test them one at a time**, and the next
step is more seeds or a statistic that is not the delay. `Ethcoax.Deference Time (sec)` is now
computed the way the reference computes it, which is what adding it to the case needed.

**Two light-point lines slipped from `pass` to `inconclusive` and no behaviour was lost.** Both
stay inside their bands (-1.77 % of 2.98 %, -0.55 % of 0.945 %) and both are at the light point,
where a per-second rate series holds about 25 samples in the window and one sample crossing the
window edge is worth about 4 %. The cause is not deference: the new statistic wire puts events in
the queue that were not there before, every later event's sequence number shifts, and the event
key breaks same-time ties on that sequence. Two checks say the model did not lose anything - a
six-station segment at the loaded interval over six seeds offers and receives the same frames to
within those still in flight at the cutoff (0 to 2 of about 4900, no stalls, no station reaching
the 16-attempt limit), and the three `[isolation]` geometries still read 1.64 collisions per
forced event. Section 13 of `sim/validation/cases/eth-coax-collisions.md` has both measurements.

#### What the independent audit of the case changed (2026-12-10)

`sim/validation/cases/eth-coax-collisions.md` section 10 is the audit; what it changed here is the
**stated cause** (the "no propagation delay" sentence above, now corrected and measured both ways)
and nothing about the magnitude. Two of its findings are worth repeating in this document:

* the two statistics that failed hardest are **not independent evidence**, and they are not
  independent now that they agree either, which is why "6 pass" is five independent agreements and
  one corroboration. On each side the collision
  count equals the frames offered times the excess of the attempts per frame over 1, to within half
  a percent on all four measurements - 0.1469 x 1495 = 219.6 against 219.75, 1.0822 x 3466 = 3751
  against 3751.75 on the reference side (its two collision counts corrected for the edge artefacts
  below); 0.0222 x 1492 = 33.1 against 33.2 and 0.1678 x 3470 = 582.3
  against 582.1 on ours. They are two readings of one quantity, and that is exactly why their
  agreeing with each other on each side is a *check on the pairing* rather than a second
  disagreement: whatever "Collision Count" means on the reference side, it is counting the same
  retransmissions its own attempts statistic counts, and so is ours;
* the reference-side collision counts in the table above are each **two too high** (221.75 should
  be about 219.75 and 3753.75 about 3751.75), because the summary export's element count includes
  the converter's own "Vector end" row and the clip also pulls in the one collision sample
  immediately before the window. Measured on seed 1: 196 in the file, 194 inside [5, 30) s. It was
  1.0 % and 0.05 % on a disagreement of 85 %, and now that the disagreement is 2.05 % and 1.90 %
  it is a third and a thirtieth of what remains - so **our collision counts are closer to the
  reference's true value than the table says**: 217.2 against about 219.75 is -1.2 %, not -2.05 %,
  and 3682.5 against about 3751.75 is -1.85 %. The bias is not corrected in `opnet.ref`, because
  correcting a reference file by hand is worse than recording the bias; it is recorded in section 5
  of the case notes and it now matters enough to say out loud.

  **Half of it is corrected now (2026-12-12), by a re-capture and not by hand.** The two causes
  are separable and only one of them is decidable from the file: a row whose `Max Time` reaches the
  run's duration has counted the converter's terminator, which `opnet_export.cpp` now subtracts
  when the staging file declares the run's `-duration`. The twenty runs were re-captured so that
  their staging files do (the numbers come back bit-identical, so it is a re-export and not a new
  experiment), and the two reference collision counts are now **220.75 and 3752.75** - one lower
  each, exactly the terminator. What remains is the second cause, the one pre-window collision
  sample the converter's lower clip keeps, worth another 1 per seed and not removable from a
  summary export at all: on seed 1 the file now holds 195 where 194 is the true count inside
  [5, 30) s. So the estimate above was right in total and is now right in halves. The four
  bit-counting sums in the file are exact after the correction - 11 824 000 bits for seed 1, the
  value the audit summed by hand from the raw series - because their pre-window sample happens to
  be a zero. The verdicts and the bands did not move; see section 12 of the case notes.

#### Independent reading: the same medium with nothing deferring on it (2026-12-10)

`aloha-bus-collisions` is the case that bounds this issue, and it bounds it tightly: **the shortfall
does not appear when the deference machinery is taken out of the path.** 120 transmit-only stations
offer Poisson traffic to a shared bus at three offered loads and one receive-only monitor taps the
same bus. The stations have no receiver and no MAC, so carrier sense is not disabled but physically
impossible and nothing in a station can defer; whatever that case measures is the medium.

Twenty-four paired seeds a side, window `[5, 45)` s, against the reference scenario `NLAL-aloha3`:

| offered load | destroyed receptions per offered packet, reference | ours | ours / reference |
|---|---|---|---|
| `G = 0.25` packets per packet time | 0.390095 | 0.390041 | **0.99986** |
| `G = 0.5` | 0.629375 | 0.629089 | **0.99955** |
| `G = 1` | 0.863457 | 0.862909 | **0.99936** |

33748 destroyed receptions per run against 33702 at the heaviest load, 0.13 % apart, where the two
rows of the coax table above read 0.149 and 0.155. All twelve of that case's comparisons pass, the
offered-load control included, and the accepted count comes back down past the throughput peak to
0.739 of it where the reference comes back to 0.738.

Two things follow for this issue.

* **The medium's collision machinery is correct and is not the cause.** Overlap detection, the
  rejection of an overlapped reception and the two-packet-time vulnerability period are all
  exercised at three loads, one of them where 86 % of receptions are destroyed, and they agree with
  the reference simulator to 0.07 % and with the ALOHA closed form to 0.41 %.
* **The geometry is not the cause either, and that is the sharper statement.** The isolation table
  above has the row "the three taps at the SAME place (zero propagation)" reading **zero
  collisions**. Every tap in the ALOHA case is at the same place and it reads the full ALOHA
  collision rate. The geometry that suppresses every collision with a deference process in the path
  suppresses none without one, which is the event-key tie of "The cause" above and nothing else.

So the fix stated above - let an already-due deference release win against a carrier arriving at
the same timestamp, in `eth_defer_v2` / `EthernetMac`'s DEF_WAIT handling - is in the right place,
and "nothing needs to change in the medium" is now measured rather than argued.
`sim/validation/cases/aloha-bus-collisions.md` section 9 is the long form.

### Issue E-V9 (FIXED 2026-12-11, was OURS): our bus LINK throughput counted transmissions, theirs counts accepted receptions

Found by `aloha-bus-collisions` while its statistics were being identified (2026-12-10). It is a
difference in *what a statistic counts*, not in any modelled behaviour, and it is invisible on a
lossless medium - which is why the two uncontended bus cases never saw it.

`Network::Impl::tx_end` records `thr_bits` and `thr_pkts` on the transmitter channel **and on the
link's own statistics** (`t.lst`) at the instant a transmission finishes, accepted or not. On the
reference side the bus link's `bus.throughput (packets/sec)` and `(bits/sec)` series were, over
three loads and every seed, **sample-for-sample identical to the monitor receiver's own
`bus receiver.throughput`** - same element count, same mean, same variance - so there the link
statistic is the union over the bus's *receivers* of ACCEPTED receptions.

Measured on the ALOHA scenario, 120 transmit-only stations and one receive-only monitor:

| offered load | transmissions in the window | accepted at the monitor | our link reads | theirs reads |
|---|---|---|---|---|
| `G = 0.25` | 9766 | 5948 | the 9766 | the 5948 |
| `G = 0.5` | 19531 | 7245 | the 19531 | the 7245 |
| `G = 1` | 39063 | 5375 | the 39063 | the 5375 |

At `G = 1` that is a factor of 7.3. On a medium where nothing is ever lost the two definitions
coincide exactly, which is why `eth-coax-bus-csmacd` and `eth-switched-lan` agree on their link
numbers to the bit, and why this went unnoticed until a case was built in which most packets die.

**Fixed.** A bus link's `thr_bits` and `thr_pkts` are now written on the accepted-reception path
beside `r.lst->loss`, and the bus case is excluded from the transmitter-side link writes, so the
link's two statistics finally share one denominator - which is what the issue was: not that
either write site was wrong on its own, but that one link object published two statistics counted
over different things.

The module now carries the reference's TWO definitions rather than averaging them into one rule.
A point-to-point direction's throughput stays the transmitter's, written as a held level from the
first bit (issue N-V1 measured that directly: an accepted reception would land a transmission
time later, and it does not). A bus's is the union over the medium's receivers of accepted
receptions.

The isolation test that PINNED the defect now asserts the agreement, and it checks the
reference's own fact rather than a number of ours: the link series and the receiver series must
be identical in both count and sum, for packets and for bits. That is stronger than any single
figure, because it fails if either series moves without the other.

One consequence is inherited with the definition and is written down here rather than discovered
later: with two receivers tapped onto one bus, an accepted packet is counted TWICE, because the
statistic is a union over receivers. A single-receiver scenario is the only one in which the two
sides can be compared at all.

All eleven validation cases were re-run after the fix: 145 pass, 0 fail, 4 inconclusive -
unchanged. Worth stating plainly: that run does not confirm the new definition, because no
shipped case compares a bus link's throughput against the reference. It confirms the fix broke
nothing; the evidence for the definition is the measurement above and the test that now requires
the same identity of ours.

Two consequences worth stating:

* the reference's definition makes the link statistic a function of how many receivers are tapped
  onto the medium: with two monitors it would count each accepted packet twice. Ours does not. A
  single-receiver scenario is the only one in which the two can be compared at all.
* `low-level bus.packet loss ratio` is NOT affected: both sides write it once per reception at the
  receiver and mirror it onto the link, and on the diagnostic run the reference's link copy was
  identical to its receiver copy, exactly as ours is.

#### The evidence, line by line (completed 2026-12-10)

Three independent readings, so that a reader does not have to take the paragraph above on trust.

**Our side, at the write sites in `sim/modules/netmodel/src/network.cpp`.** There are exactly two,
and they disagree with each other:

* `Network::Impl::tx_end` records `t.lst->thr_bits` and `t.lst->thr_pkts` unconditionally, in the
  same breath as the transmitter channel's own copies. It runs once per transmission that finishes,
  and no information about the fate of that transmission exists at that point - the receptions it
  caused have not been closed yet.
* `Network::Impl::rx_end` records `r.lst->loss` as `accept ? 0 : 1` once per reception, and the
  receiver channel's `r.st.thr_bits` / `r.st.thr_pkts` **only** under `if (td.accept)`.

So within one link object the loss ratio is a per-reception quantity and the throughput is a
per-transmission one. That is the defect: not that either site is wrong on its own, but that the
link publishes two statistics with two different denominators.

**Our side, as a measurement.** `sim/modules/validate/tests/test_case_aloha_bus_collisions.cpp`,
tag `[isolation]`, builds the smallest scenario that separates the two: three transmit-only
stations and one receive-only monitor on one bus, all taps at the same position, one packet time
1.024 ms, each station sending every 4 ms with starts at 1.000, 1.500 and 3.000 ms - so the first
two always overlap, the third never does, and **exactly one transmission in three is accepted by
construction, on every period**. Over 1 s:

| statistic | reads | should read on the reference's definition |
|---|---|---|
| `bus` `bus.throughput (packets/sec)` count and sum | **750** | 250 |
| `mon.bus_rx0.channel [0]` `bus receiver.throughput (packets/sec)` sum | 250 | 250 |
| `mon.bus_rx0.channel [0]` `bus receiver.packet loss ratio` count / mean | 750 / 2/3 | 750 / 2/3 |
| `bus` `low-level bus.packet loss ratio` count / mean | 750 / 2/3 | 750 / 2/3 |

**Their side.** The bus link's `bus.throughput` series was compared with the monitor receiver's own
`bus receiver.throughput` series on the capture's own cross-check probes, at all three loads and
every seed, and the two were sample-for-sample identical - same element count, same mean, same
extremes. Those probes were exported but are deliberately not checked in: the case keeps the link
out of its comparisons (next paragraph), so there is nothing for a reference number to be compared
against. The staging exports are in the reference-tooling tree outside this repository.

#### The size, and what it does and does not affect

The ratio is the reciprocal of the ALOHA throughput fraction, so it grows with the load:

| offered load | our link / their link |
|---|---|
| `G = 0.25` | **1.64x** |
| `G = 0.5` | **2.70x** |
| `G = 1` | **7.27x** |

and it is exactly 1.00 on a medium where nothing is lost, which is why `eth-coax-bus-csmacd` and
`eth-switched-lan` agree on their link numbers to the bit.

**No comparison of `aloha-bus-collisions` is affected.** All twelve of its numbers are read off the
monitor's receiver channel, where the two sides' definitions coincide; the case's own test checks
that each of its twelve `StatTarget`s owns a `.bus_rx0.channel [0]` statistic, so a later edit
cannot route one through the link without the test saying so. No other shipped case compares a bus
link's throughput on a lossy medium. The issue is therefore a real defect with, today, no wrong
number in any verdict - which is the only reason it can be left open.

#### Left open on purpose, and whose it is

**The fix belongs to the netmodel module** and is not made on the validation branch that found it.
It is one move: a bus link's `thr_bits` and `thr_pkts` belong on the accepted-reception path in
`rx_end`, beside `r.lst->loss` and under the same `td.accept` guard as the receiver channel's own
copies, instead of in `tx_end`. It needs the netmodel module's own tests and it should be judged
against the kernel's definition of a link statistic rather than against making a comparison look
better - and it needs one decision this document cannot make for it: the reference's definition
makes the statistic a function of how many receivers are tapped on the medium (with two monitors it
would count each accepted packet twice), so "the union over the bus's receivers" is a choice and
not an identity, and a single-receiver scenario is the only one in which the two definitions can be
compared at all.

`sim/docs/netmodel.md`'s statistic table describes the current behaviour and will need the same
correction when the fix lands. The `[isolation]` test above pins today's numbers, so the issue
cannot be closed by accident; it will fail on the day the fix lands, which is when this issue
should be closed by hand.

### Issue E-V2 (withdrawn): local statistics ARE capturable, and as raw samples

What this document said on 2026-12-09: "only `Ethcoax.Delay (sec)` can be captured at all", because
`-record_gstats TRUE` records global statistics only and the probe route was believed to crash.
The first half is still true and measured - all 37 rows of a `-record_gstats TRUE` export are
`<group>.<statistic>` with no node path. The conclusion was wrong, because the probe route works
(E-V3).

The caveat this issue carried until today - that the one probe-collected vector read end to end was
a 101-point **bucket grid** rather than a sample series - is also gone, and it was never a property
of the route. `capture mode` is an attribute of each probe; its values are `"normal"`,
`"sample/<n>"`, `"bucket/<n>/<mode>"` and `"glitch removal"`, and **`"normal"` records every
sample**. The grid came from the shipped probe file, whose probes are set to
`bucket/default total/time average`. Our probe list sets `"normal"`, and a probe-collected vector
is then the raw series, reducible with exactly our own arithmetic. None of the three local
statistics of `eth-coax-bus-csmacd` carries a caveat any more.

The composition of a local hierarchical name is also corrected by measurement on our own scenario:

    <subnet>.<node>.<module>.<group>.<statistic>     seg.s1.mac.Ethcoax.Traffic Received (bits/sec)
    annotation column:  "<module> of <subnet>.<node>"

The module **is** in the name when the probe names a module; the earlier reading
(`<network>.<node>.<group>.<statistic>`) came from a probe file that named none. A global statistic
keeps its bare `<group>.<statistic>`.

### Issue E-V3 (withdrawn): `-probe` takes a NAME, not a path

`-probe` never crashed. It is a result-set **name** resolved against the model directory
(`mod_dirs`), exactly like `-ov_file` - the same lesson, in the same place, one argument later.

Measured 2026-12-10, reproducing the "smallest reproduction" this document gave verbatim
(`-duration 300 -seed 1001 -probe "<op_models>\LANs-coaxial_ethernet.pb.m"`): the run does **not**
abort. It prints

    <<< Recoverable Error >>> Unable to read result collection file (<the path>)
    T (0), EV (-), MOD (NONE), PROC (sim_load_models)

and then completes normally - 319,787 events, "Simulation Completed", 0.08 s - having recorded
nothing. Re-run with `-probe LANs-coaxial_ethernet` and nothing else changed, it records the 315
rows of E-V2. The expensive failure mode is therefore silence, not a crash, which is why
`fetch_reference.sh` refuses a `-probe` argument carrying a directory separator, a drive letter or
the `.pb.m` extension *before* a simulation is paid for, and passes a bare name with the current
directory set to the model directory.

The "Invalid Memory Access" abort that was attributed to `-probe` is real, but it belongs to
`op_cvov -vector_data` asked for every vector; that one reproduces, and the capture script refuses
it (section 12 of sim/docs/validation.md).

### Issue E-V4 (open, on the reference side): the installed `sink` process model is damaged

This is not a defect of ours and not one we can fix in place, but it is in the path of every coax
station scenario, so it is written down here.

`ethcoax_station_adv` - the only shipped coax station node model - contains a module whose process
model is `sink`. The installed `sink.pr.m` carries two states no sink needs (`st_12`, `st_13`) and
a second **unconditional** transition out of `DISCARD` beside the original `DISCARD -> DISCARD`
self transition. Two transitions with an empty condition leave the same state, so the FSM is
ambiguous and the run aborts on the first packet the sink receives. The abort reports that more
than one transition out of `DISCARD` was true, and names the instant (t = 0.100821 s), the event
number, the module (the `sink` of s1) and the kernel procedure that caught it. (That is our
wording: the reference's own message text is quoted only outside this repository, in
`~/netlab-oracles/opnet/ema/README.md`.)

Evidence that the file was modified in place rather than shipped this way: of every process model
in the installed `std/base` library, `sink.pr.m` is the only one whose tfile header names this
machine and user (`DOCKERW-5LKQBAQ` / `Docker`), format `145A` and revision `2`; all the others
name the vendor's build host and revision 1. No shipped example scenario uses a node model
containing a `sink` module, which is why nothing had hit it before.

Workaround, explicit rather than silent: `nlfix.em.c` writes two repaired **copies** into the model
directory and never writes to the installation - `nl_sink` (the same process model with that one
transition destroyed, nothing else changed) and `nl_ethcoax_station` (`ethcoax_station_adv` with
its sink module's `process model` attribute pointed at `nl_sink`). The scenario uses
`nl_ethcoax_station`. The sink discards packets and registers nothing this case compares
(`Traffic Sink.*`, none of which is in the case), so the repair cannot move a compared number.

The remaining risk this leaves is narrow and worth naming: if the damaged edit touched anything
else in that file, the repair restores a model that is *not* the vendor's. The only compared
quantities are written by the MAC, which was not touched, so the comparison below does not depend
on it; a future case that compares `Traffic Sink.*` on a coax station would.

### A difference worth knowing before the next comparison

A statistic that a model *registers* but never *writes* behaves differently on the two sides. The
reference's summary export still has a row for it; our results run directory simply has no vector
for it. A comparison of such a statistic would be a confident `0` on their side and an `error` on
ours. `build_reference` refuses those rows by name instead of turning one into a reference value
(`sim/modules/validate/src/opnet_export.cpp`). Measured shapes of such a row, all three refused:
`# elements` equal to the number of objects and 0 in every other column; `# elements` 1 with every
other column *empty*; every column empty, the count included. The count itself cannot be part of
the test, because a summary export cannot distinguish "never written" from "one sample of value 0
at t = 0" - only the series export can, so that statistic has to be captured as a series.

This case met that shape immediately and it is a fidelity result rather than a nuisance:
`seg.s0.mac.Ethcoax.Traffic Received (bits/sec)` has an **empty** summary row, because s0 receives
from nobody - exactly the asymmetry the case was built around. The statistic the case compares is
s1's, which does receive.

## 8. The ICI this module shares with `arp` (fixed 2026-12-17)

`ip_mac_req` is declared by this module and by `arp`. `ip/ip_mac_req.ic.m` declares five
attributes — `dest_addr`, `protocol_type`, `vlan_id`, `src_mac_addr` and the structure `hsrp_info`
— and this module declared only the first four. A format is found by name, so the module that
registers second loses every write to an attribute the registered definition does not have, and
`set_*` returns an error its call site discards.

This module is the lower layer, so it registers first in an ordinary node. That made the loss the
usual case rather than the rare one: `arp/src/ip_arp_v4.cpp` writes `hsrp_info` on every
`ip_mac_req` it builds, and the write was refused. Measured on the development build (`bmerged`,
Debug, ASan/UBSan) with the exact write that file makes:

```
before, ethernet first: fields=4  hsrp_info declared=NO   set_uint -> REFUSED
before, arp      first: fields=5  hsrp_info declared=yes  set_uint -> ok
after,  either:         fields=5  hsrp_info declared=yes  set_uint -> ok
```

The attribute is now declared here too, as the same opaque handle `arp` uses — a handle into the
owning module's pool, never a pointer value (`sim/CONTRACT.md`). The four plain integers of both
declarations are now width-free, which is what the reference's file says and what section 24 of
`sim/docs/validation.md` measured the cost of getting wrong; no loss was measured from the widths
on this particular format.

`netlab_format_agreement_tests` holds it: a case asserts, in both registration orders, that the
format has five attributes with `hsrp_info` last and unsigned, that the four integers are
width-free, and that `arp`'s write round-trips. Checked by removing the attribute again — the
census case and the new case both failed.

### `state_vars` describes our own state (2026-12-17)

This module's `FsmDef::state_vars` (and `temp_vars`) list the members its own classes declare, in
our names and our C++ types — not the reference's state-variable block, which is C in the
reference's header types and identifiers. `sim/CONTRACT.md`'s clean-room rule enumerates what may
be taken from the installation and a declaration is not on that list. The convention is in
`sim/docs/model-authoring.md`; the change and what it was measured against are in
`sim/docs/validation.md` section 28.
