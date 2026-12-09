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

## 7. Validation against the reference simulator (status 2026-12-09)

`sim/validation` has one Ethernet case, `eth-coax-bus-csmacd`: four stations on one 10Base2
coaxial segment built through `EthBuilder`, at a deliberately collision-free operating point so
that all four compared numbers are exact. It passes against closed-form ground truth
(sim/docs/validation.md). **Nothing in the Ethernet layer has been compared with the reference
simulator yet**, and the three things that block it are specific, not vague.

### Issue E-V1: no reference scenario exists that today's modules can reproduce

The reference installation ships ~45 example projects, and none of them is a comparable Ethernet
scenario:

* `LANs-coaxial_ethernet` is the one that runs (it is the scenario of the first real capture). Its
  traffic comes entirely from the application/profile framework - the node models are
  `ethcoax_wkstn` and `ethcoax_server` carrying "File Transfer (Heavy/Light)", "Database Access
  (Heavy/Light)", "Email (Heavy)", "Web Browsing (Light HTTP1.1)" and "Executive Video" profiles
  per station - so reproducing it means reproducing several dozen standard application-definition
  defaults *and* H.323 call signalling (the capture shows `H323.*` statistics registered), none of
  which has been checked against the installation. Its per-station profile parameters are also
  scenario-specific values inside a proprietary binary model file.
* `RPG_Traf_Gen-over_Ethernet` drives its stations from the raw packet generator with self-similar
  arrival processes (`Sup-FRP`, `PowON-PowOFF`, `H-FSNDP`, `F-FSNDP-EF`), which this module set
  does not have.
* A search of the whole `example_networks` directory finds **no** scenario that uses
  `ethcoax_station` (the simple coax station: generator + MAC + deference + bus transceivers) or
  `bursty_source` at all.

So the first comparable Ethernet case needs a scenario *built* on the reference side. The recipe is
in the case's `opnet_note`, and it is a few GUI steps (Rapid Configuration, a bus of
`ethcoax_station` nodes, one attribute edit applied to the selection), not a modelling exercise.
Until it exists, every Ethernet number in this project is checked against theory only.

### Issue E-V2: only `Ethcoax.Delay (sec)` can be captured at all

Measured: the batch runner records nothing unless it is told to, and the only instruction that
works records **global** statistics only - all 37 names in a real `-record_gstats TRUE` export are
`<group>.<statistic>` with no node path. The other route, a probe file, aborts the run (E-V3). And
the installed coax MAC registers exactly one global statistic:

| statistic | scope in the reference model | capturable today |
|---|---|---|
| `Ethcoax.Delay (sec)` | local **and** global | yes, as `Ethcoax.Delay (sec)` |
| `Ethcoax.Load` (bits, packets, bits/sec, packets/sec) | local | no |
| `Ethcoax.Traffic Received` (bits, packets, bits/sec, packets/sec) | local | no |
| `Ethcoax.Collision Count` | local | no |
| `Ethcoax.Transmission Attempts` | local | no |
| `Ethcoax.Frame Waiting` | local | no |

Our module matches that split exactly (only the delay is registered globally, `src/mac.cpp`), which
is itself a fidelity check that passed. But it means a captured Ethernet case can compare **one**
number per scenario until E-V3 is fixed, and the other three statistics of `eth-coax-bus-csmacd`
are marked `opnet_unreachable` for that reason.

### Issue E-V3: the probe route aborts the run

Passing `-probe <the scenario's own probe file>` ended the run with "program abort -- Invalid
Memory Access" (package Vos) instead of collecting the probes' vectors. Unresolved. Smallest
reproduction: the `LANs-coaxial_ethernet` scenario, `-duration 300 -seed 1001`, with
`-probe "<op_models>\LANs-coaxial_ethernet.pb.m"` and nothing else changed; the same command
without `-probe` and with `-record_gstats TRUE` completes in 0.06 s. `fetch_reference.sh` refuses
the probe route until this is understood (`NETLAB_OPNET_ALLOW_PROBE=1` to work on it).

### A difference worth knowing before the first comparison

A statistic that a model *registers* but never *writes* behaves differently on the two sides. The
reference's summary export still has a row for it, carrying `# elements` equal to the number of
objects that registered it and 0 in every other column; our results run directory simply has no
vector for it. A comparison of such a statistic would be a confident `0` on their side and an
`error` on ours. `build_reference` now refuses those rows by name rather than turning one into a
reference value (`sim/modules/validate/src/opnet_export.cpp`).
