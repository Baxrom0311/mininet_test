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

`sim/validation` has one Ethernet case, `eth-coax-bus-csmacd`: four stations on one 10Base2
coaxial segment built through `EthBuilder`, at a deliberately collision-free operating point so
that all four compared numbers are exact.

**The Ethernet layer is now compared with the reference simulator.** The comparable scenario
exists on its side - built by an EMA program rather than in the GUI, which is what closed E-V1 -
and the case's `opnet.ref` holds ten runs of it. The numbers are in
`sim/docs/validation.md` sections 6 and 13; the short form is that all four statistics agree, each
of them exactly, and the two sides are deterministic at this operating point so the verdict is the
exact check `|d| <= Delta` and not a t-test.

### The first comparison, and what it says

`netlab-validate run eth-coax-bus-csmacd`, ten seeds on each side (1, 9001, 17001, ..., 73001),
window [10, 100) s, reference numbers from `sim/validation/reference/eth-coax-bus-csmacd/opnet.ref`:

| statistic | reduction | reference | ours | difference | band | verdict |
|---|---|---|---|---|---|---|
| `(global)` `Ethcoax.Delay (sec)` | mean | 0.00012105000000066155 s | 0.00012104999999996998 s | 6.92e-16 s (-5.7e-12 relative) | 1e-15 s | pass |
| `s0.mac` `Ethcoax.Load (bits/sec)` | sum/time | 100000 | 100000 | 0 (bit-identical) | 1e-7 | pass |
| `s1.mac` `Ethcoax.Traffic Received (bits/sec)` | sum/time | 100000 | 100000 | 0 (bit-identical) | 1e-7 | pass |
| `s0.mac` `Ethcoax.Transmission Attempts` | mean | 1 | 1 | 0 (bit-identical) | 1e-12 | pass |

Both sides are **deterministic** at this operating point: all ten runs of ours and all ten runs of
the reference give the same number to the last bit, so the verdict rule takes the exact branch
(`|d| <= Delta`) and no t-test is involved. That is the strongest form this harness can report, and
it is only available because the operating point was chosen to be collision-free.

**There is no disagreement to report, and that is the result.** The one non-zero difference is the
frame delay, 6.9e-16 s on a 1.2105e-4 s quantity - 5.7 parts in 10^12, which is the floating-point
accumulation of ~36000 additions of the same value and not a modelling difference. The two sides
even bracket the exact closed form: the reference's mean sits 6.6e-16 s above
`(1000 + 208)/1e7 + 2.5e-7` and ours 3e-17 s below it.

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
  collision-free by construction. That is the next case and it needs no new tooling: the scenario
  builder takes the interarrival as an argument, so the loaded point is one command on each side.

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
ambiguous and the run aborts on the first packet the sink receives:

    Multiple true transitions from state (DISCARD)
    T (0.100821), EV (70), MOD (top.seg.s1.sink), PROC (sim_pro_err_transit)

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
