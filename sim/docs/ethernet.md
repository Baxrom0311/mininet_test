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

## 7. Validation against the reference simulator (status 2026-12-10)

`sim/validation` has one Ethernet case, `eth-coax-bus-csmacd`: four stations on one 10Base2
coaxial segment built through `EthBuilder`, at a deliberately collision-free operating point so
that all four compared numbers are exact. It passes against closed-form ground truth
(sim/docs/validation.md). **Nothing in the Ethernet layer has been compared with the reference
simulator yet.** On 2026-12-09 this section listed three blockers; a second measurement session on
2026-12-10 showed that two of the three did not exist. What is left is one, and it is a GUI task.

### Issue E-V1 (open): no shipped reference scenario is a comparable Ethernet scenario

Measured 2026-12-10, replacing a weaker claim and a wrong count:

* the `example_networks` directory holds **398** `<project>-<scenario>.nt.m` files (`dir /b *.nt.m
  | find /c /v ""`), not the "~45 example projects" this document used to say. All 398 are
  text-searchable, so a negative search result over them is sound.
* **no** scenario uses `ethcoax_station` (the simple coax station: generator + MAC + deference +
  bus transceivers) and **none** uses `bursty_source`. Both searches return zero files.
* exactly one scenario uses the coax station models at all - the shared-coax LAN that every
  capture on this branch was taken from - and it uses `ethcoax_wkstn` x10 plus `ethcoax_server`,
  driven entirely from the application/profile framework (File Transfer, Database Access, Email,
  Web Browsing, Executive Video) with H.323 call signalling on top.
* the sentence "every one of them drives its traffic from the application/profile framework or
  from a self-similar raw generator" was **false** and is withdrawn. Eight scenarios drive plain
  `ethernet_station` / `ethernet_station_adv` nodes, and the nearest one of those carries two
  `ethernet_station_adv` nodes with raw "Traffic Generation Parameters" - an exponential
  interarrival and an exponential packet size - which is a raw-generator Ethernet arm.

The search was re-run over station and generator names rather than the two names the first version
checked. Counts over the 398 files:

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

None of the 35 raw-generator scenarios is on a coaxial bus: the two files that mention `ethcoax` at
all are not among them, and no file uses the `Eth_Coax` link model.

That arm still cannot stand in for this case, for reasons that are about the model and not about
the search: those stations sit on 10BaseT links into hubs and a switch rather than on a shared
coaxial bus, so they are a different MAC, a different statistic group (`Ethernet.*`, not
`Ethcoax.*`) and a different medium with no tap geometry; and the one scenario that mixes a
self-similar and an exponential generator mixes them in **one** network, so its single global
Ethernet delay statistic merges the two arms and could not be attributed to either.

So the first comparable Ethernet case still needs a scenario *built* on the reference side. The
recipe is in the case's `opnet_note`, and it is a few GUI steps (Rapid Configuration, a bus of
`ethcoax_station` nodes, one attribute edit applied to the selection), not a modelling exercise.
Until it exists, every Ethernet number in this project is checked against theory only. A
hub-based `ethernet_station` scenario is a *different* candidate case for later, once this module
has a hub model worth comparing.

### Issue E-V2 (withdrawn): local statistics ARE capturable

What this document said on 2026-12-09: "only `Ethcoax.Delay (sec)` can be captured at all", because
`-record_gstats TRUE` records global statistics only and the probe route was believed to crash.
The first half is still true and measured - all 37 rows of a `-record_gstats TRUE` export are
`<group>.<statistic>` with no node path. The conclusion was wrong, because the probe route works
(E-V3).

Measured 2026-12-10, with `-probe <name>` on the same shipped scenario: the container holds **315**
statistic rows instead of 37, and the local ones carry their full hierarchical name. So the
composition of a local name is no longer unknown either:

    <network>.<node>.<group>.<statistic>        e.g. ...Ethcoax.Load (bits/sec), ...Ethcoax.Deference Time (sec)
    annotation column: "<node> of <network>"

and link statistics appear the same way (`<network>.<link>.bus.utilization`,
`<network>.<link>.bus.throughput (bits/sec)`). The split our module makes - the delay registered
both locally and globally, the other eleven locally only - is unchanged and still matches the
installed model; what changes is that "locally only" no longer means "not capturable". The three
local statistics of `eth-coax-bus-csmacd` therefore no longer carry `opnet_unreachable`; they carry
the pattern they will be captured with and one honest caveat, below.

One caveat IS open, and it is about the shape of the data rather than the route: the one
probe-collected vector read end to end came out as a **bucket grid** - 101 points three seconds
apart over [0, 300] s - and not as the raw sample series. Buckets with no data print the word
`Undefined` and the last grid point prints `Vector end`. Whether a probe can instead be set to
record every sample is a setting on the probe and has not been measured; until it is, a local
statistic captured this way cannot be reduced with the same arithmetic as our own samples.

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
`fetch_reference.sh` now refuses a `-probe` argument carrying a directory separator, a drive letter
or the `.pb.m` extension *before* a simulation is paid for, and passes a bare name with the current
directory set to the model directory.

The "Invalid Memory Access" abort that was attributed to `-probe` is real, but it belongs to
`op_cvov -vector_data` asked for every vector; that one reproduces, and the capture script refuses
it (section 12 of sim/docs/validation.md).

### A difference worth knowing before the first comparison

A statistic that a model *registers* but never *writes* behaves differently on the two sides. The
reference's summary export still has a row for it; our results run directory simply has no vector
for it. A comparison of such a statistic would be a confident `0` on their side and an `error` on
ours. `build_reference` refuses those rows by name instead of turning one into a reference value
(`sim/modules/validate/src/opnet_export.cpp`). Measured shapes of such a row, all three refused:
`# elements` equal to the number of objects and 0 in every other column; `# elements` 1 with every
other column *empty*; every column empty, the count included. The count itself cannot be part of
the test, because a summary export cannot distinguish "never written" from "one sample of value 0
at t = 0" - only the series export can, so that statistic has to be captured as a series.
