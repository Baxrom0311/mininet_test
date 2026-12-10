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

### Issue E-V5 (open, OURS): `Ethcoax.Load` is an impulse here and a held level there

This is the one real modelling difference the first comparison found. It does not make the case
fail - it is invisible to every reduction the case uses - and it is written up rather than fixed,
because fixing a model to make a comparison look better is the one thing this harness exists to
prevent. It is a defect of ours all the same.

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

**What we do.** `EthernetMac::write_load_stats` (`sim/modules/ethernet/src/mac.cpp`) writes the
value and the 0 back to back at the accept instant, for all four `Load` statistics:

    op_stat_write (load_bitsec_, bits);
    op_stat_write (load_bitsec_, 0.0);

so our `Ethcoax.Load` is an *impulse* of zero width. `sim/docs/spec-ethernet-arp.md` section 5.3
specifies it that way ("write 1.0 then 0.0", "size-of-payload then 0.0"), so the spec is what is
wrong, not just the code - and the spec row says in its own header that the write sequence "matters
for OPNET's bucket/sum-time capture modes", which is exactly the sensitivity it then gets wrong.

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

**What is not measured.** Only `Load (bits/sec)` was probed. Whether `Load (bits)`,
`(packets)` and `(packets/sec)` have the same shape on the reference side is untested - the
scenario's probe list does not carry probes for them - so the fix should not be applied to those
three on the assumption that they behave like the measured one.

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

**Also measured, and NOT a difference:** `Ethcoax.Traffic Received (bits/sec)` is an impulse on
both sides (the reference writes its 1000 and its 0 at the same timestamp, `0.10012105` twice), and
`Ethcoax.Transmission Attempts` is written at the end of transmission on both sides. So this is
specific to `Load`, not a general disagreement about how statistics are written. (The *non-coax*
MAC's `Ethernet.Traffic Received (bits/sec)` is an impulse on both sides too, but it does not carry
the same number of rows: issue **E-V7** below, found by `eth-switched-lan`.)

### Issue E-V7 (open, OURS): the station MAC's per-second `Traffic Received` is one zero short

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

**What we do.** `EthernetMac` writes the value and one zero to each of the four
(`sim/modules/ethernet/src/mac.cpp`, the reception path): two rows per frame, for all four.

`sim/docs/spec-ethernet-arp.md` section 5.3's statistic table already carries the rule - its
`Traffic Received` row ends with "Extra 0.0 written again to `(bits/sec)` and `(packets/sec)`" - so
unlike E-V5 the spec is right here and the implementation is what drifted from it. That is why this
is an implementation defect and not a specification defect.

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

It is quantified and left **unfixed**, for the same reason as E-V5: the ethernet module's code is
not this case's to change, and a model edited to make a comparison look better is what this harness
exists to prevent. The fix is one `op_stat_write` of 0.0 to each of the two per-second
`Traffic Received` statistics on the reception path, which is what the spec row already says.

### Issue E-V8 (open, OURS): their MAC rate vectors end with a pair of zeros at `t = duration`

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

Left **unfixed**, for the same reason as E-V5 and E-V7: the ethernet module's code is not this
case's to change, and a model edited to make a comparison look better is what this harness exists
to prevent. The fix, now that the cause is known, is one write of 0 to each per-second `Ethernet.*`
statistic of `EthernetMac` when the simulation ends - and it must NOT be given to the bridge's
dispatch or to the coax MAC, which measurably do not do it.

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

### Issue E-V6 (open, OURS): two stations that DEFER to the same frame usually do not collide

Found by `eth-coax-collisions`, the loaded coaxial case (2026-12-10). It is the first disagreement
with the reference simulator that **changes a compared number**, and it is large: at the two
operating points the case measures, our stations collide **6.7 and 6.4 times less often** than the
reference's, and at the loaded point our mean frame delay is **2.6 times smaller**.

It is also **bounded**: `aloha-bus-collisions` ran the same bus medium with no deference process in
the path at all and agreed with the reference simulator on the collision rate to 0.07 % at three
offered loads (see "Independent reading" below). The defect is in deference and nowhere else.

#### What was measured

Twenty paired seeds on each side, window [5, 30) s, six stations per segment, 1000-byte payloads,
one 10 Mbit/s coaxial segment per operating point. Reference numbers from
`sim/validation/reference/eth-coax-collisions/opnet.ref`:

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

Three scenarios, each three stations on one segment with a constant 10 ms interarrival, run for
200 periods. s0 fires first; the other two fire 400 us later, in the middle of s0's 820.8 us
frame, so both of them find the medium busy, both defer, and both are released one interframe gap
after it goes free. The only difference between the three is where the taps are.
(`sim/modules/validate/tests/test_case_eth_coax_collisions.cpp`, tag `[isolation]`.)

| geometry | collisions per frame at each deferring station |
|---|---|
| the two deferring stations EQUIDISTANT from the transmitter (taps 0 and 2, transmitter at tap 1, 150 ns each way) | **1.677** |
| the three taps at the SAME place (zero propagation) | **0** |
| transmitter at tap 0, deferring stations at taps 1 and 2, so the nearer one lies BETWEEN the other two | **0** |

1.677 is right: when exactly two stations start at the same instant they collide, each backs off by
`uniform{0 .. 2^k - 1}` slots after its k-th attempt, and they collide again exactly when they draw
the same number, so the expected number of collisions one of them records per forced event is
`1 + 1/2 + (1/2)(1/4) + (1/2)(1/4)(1/8) + ... = 1.6416`. A separate check in the same file shows
that two stations whose *generators* fire at the same instant also collide 1.64 times per frame.

So the MAC's collision detection, the jam, the backoff window and the retransmission counter are
all correct. What is wrong is narrower than any of them.

#### The cause

A deferring station is released by its own deference-off self interrupt, one interframe gap after
the carrier left its tap. When the other station's carrier reaches that tap at **exactly** the
instant the deference expires, the two events carry the same simulation time and our event order -
`(time, priority, source module, sequence)` - decides which wins. Every one of these modules runs
at priority 0, so the tie falls through to the source module, and the medium is created before any
station: the carrier wins, the deference process clears its own pending release, the station defers
again, and the collision never happens.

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
  three-station "between" geometry the suppressed station's deference intervals are exactly
  `2F + 2g = 1660.8 us` once per period, not the `F + g = 830.4 us` a correct release would give.
  So it does sense the second carrier, at the tie instant, and defers a second time. "It never
  senses the carrier" would have produced the same zero collisions and a different interval, and
  that reading is what this test rules out.

Two geometries reach that tie, and neither is exotic:

* **the taps are at the same place** - zero distance, so the carrier is there the moment it is
  emitted;
* **the earlier-released station lies between the transmitter and the later one**. On a line this is
  exact arithmetic rather than a coincidence: if Z transmits and X and Y defer with X nearer, then X
  is released `d(Z,X) + IFS` after the frame ends and its carrier reaches Y `d(X,Y)` later, while Y
  is released at `d(Z,Y) + IFS`. The two instants are equal precisely when
  `d(Z,Y) = d(Z,X) + d(X,Y)`, which on a line is every pair on the same side of Z.

With six taps in a line that is a large share of the deferring pairs, and the share is countable.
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

What the model should do instead: at the instant the carrier reaches the tap, both stations are
already transmitting - in 802.3 the collision is the defining event of that instant, not something
a tie-break may avoid. The fix is a strict ordering rule and nothing more: a carrier that appears
at exactly the instant a station's deference expires must not suppress that station's transmission.
It belongs in `eth_defer_v2` / `EthernetMac`'s DEF_WAIT handling - the natural shape is for the
deference process to let an already-due release win over a carrier arriving at the same timestamp,
rather than clearing its own pending self interrupt unconditionally - with the ethernet module's
own tests. Nothing needs to change in the medium: its boundaries already carry the geometry.

#### Why it is not fixed here

Fixing a model so that a comparison looks better is the one thing the validation harness exists to
prevent, and this was found by a comparison. The defect is quantified, isolated to a three-station
scenario and pinned by characterisation tests that fail loudly the moment the behaviour changes;
the fix is the ethernet module's work, under its own test suite, and it should be judged against
802.3 and against the isolation above rather than against the reference simulator's numbers.

Expect the fix to move more than the collision counter. Collisions lengthen busy periods, which
makes further stations defer, which produces further collisions, so the frame delay at the loaded
point - 2.6x apart today - is downstream of the same cause.

#### What the independent audit of the case changed (2026-12-10)

`sim/validation/cases/eth-coax-collisions.md` section 10 is the audit; what it changed here is the
**stated cause** (the "no propagation delay" sentence above, now corrected and measured both ways)
and nothing about the magnitude. Two of its findings are worth repeating in this document:

* the two statistics that fail hardest are **not independent evidence**. On each side the collision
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
  immediately before the window. Measured on seed 1: 196 in the file, 194 inside [5, 30) s. It is
  1.0 % and 0.05 % on a disagreement of 85 %.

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

### Issue E-V9 (open, OURS): our bus LINK throughput counts transmissions, theirs counts accepted receptions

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
