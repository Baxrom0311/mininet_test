# Case notes: `eth-coax-bus-csmacd`

The case itself is **data in code** (`sim/modules/validate/src/cases.cpp`), because the harness
reads a `ValidationCase` and nothing else; this file is the long form of its justification, which
does not fit in a comment, plus the recipe for the reference side.

## What the case is

Four stations tapped onto one 10Base2 coaxial Ethernet segment, assembled by
`ethernet::EthBuilder` out of the ethernet module's own process models - the bus MAC
(`ethernet_mac_v2` in its bus mode), the deference process (`eth_defer_v2`), the bus transceivers
(`eth_bus_tx` / `eth_bus_rx`) and the shared medium (`eth_bus_medium`), with a `simple_source`,
an `ethernet_mac_interface` and an `eth_sink_v2` above each MAC. That is the module graph a
reference `ethcoax_station` node is assembled from, which is the point: the case exercises the
real model stack and not a simplified stand-in.

Runner: `eth-coax-bus` in `sim/modules/validate/src/runner.cpp`.

## Why there is no `.nlm`

The `.nlm` model format carries a `netmodel` network - nodes, modules with behaviours, links,
statistics. It has no representation for a `process::Network` with FSM-table process models, so
neither this case nor `mm1-queue` can be written as an `.nlm` today; both build their network in
code. (The point-to-point case does go through `.nlm`, which is how that path stays covered.)
Nothing about the case definition would change if the format grew that representation: the runner
would be replaced by `ModelKind::Nlm` and a path.

## Every parameter, and why it has that value

| parameter | value | why |
|---|---|---|
| `stations` | 4 | enough that one station receives from two sides (s2) and one receives from nothing at all (s0) - which is what catches a reception filter that accepts everything - and still runs in about a second. |
| `data_rate_bps` | 1e7 | 10Base2 is a 10 Mbit/s medium and the coax MAC has no other rate. |
| `tap_delay_s` | 2.5e-7 | propagation between two adjacent taps. 250 ns is about 58 m of coaxial cable at 0.77c, so four taps span ~173 m, just inside the 185 m a 10Base2 segment allows. Deliberately non-zero: with zero propagation the delay statistic could not show whether propagation is in it at all. |
| `payload_bits` | 1000 | above the 512-bit minimum frame, so no padding is involved and the frame on the wire is exactly `payload + 208` bits. |
| `interval_s` | 0.01 | 100 packets/s per station, 400 frames/s on the segment - 4.8 % of the medium. More importantly `interval / stations` = 2.5 ms per slot, against 120.8 us of frame, 0.75 us of segment span and 9.6 us of interframe gap. |
| `start_s` | 0.1 | the first frame leaves after the model has settled; station *i* starts one slot later than station *i-1*, which is what staggers the streams. |
| `duration_s` / `warmup_s` | 100 / 10 | the measurement window [10, 100) s holds 36000 frames, which is plenty for an exact quantity; the warm-up only has to clear the start transient. |
| `seeds` | 5001-5003 | the operating point is deterministic, so three seeds are there to *prove* that (they come out bit-identical) rather than to average anything - the same reason the point-to-point case uses three. |
| `partitions` / `threads` | 1 / 1 | a bus medium and its taps share state and must share a partition, so this case is single-partition by construction, and the runner reports that (`RunOutcome::partitions` = 1) instead of silently dropping the requested count. `netlab-validate determinism` asks for seven configurations and reports the four that can actually differ: **one partition at 1/2/4/8 threads**, with identical numbers in all four. It cannot report partition coverage for this case, because there is none to have. |

## Why this operating point and not a loaded one

Every station offers a *periodic* stream and the streams are staggered, so no two transmissions
ever overlap on the medium. That is a choice, and it is the right one for a first comparison:

* all four numbers are then **exact**, so a disagreement with the reference simulator is a
  modelling difference and not noise, and no equivalence band has to be argued statistically;
* the mechanisms that *are* exercised - frame geometry, the tap-to-tap propagation, the span of
  the delay statistic, the reception filter, the attempt counter - are exactly the ones whose
  definition the two simulators could disagree about;
* the collision regime has no closed form. The textbook `1/(1 + 5a)` and `1/(1 + 2a e)` figures
  are approximations, so a loaded case can only be validated *against the reference simulator*,
  which is why it is the next case and not this one.

The runner refuses the case outright if `interval / stations` does not exceed one frame time plus
the propagation span plus one interframe gap, so the operating point cannot drift into contention
through a parameter edit while the analytic reference quietly stays the same.

To reach the loaded point later: lower `interval_s` towards `stations * frame_time` (about 0.5 ms
for these parameters). `Ethcoax.Collision Count` and `Ethcoax.Transmission Attempts` become the
interesting numbers; both are *local* statistics on the reference side, so that case is captured
through the probe route (`-probe <name>`, `sim/docs/ethernet.md` issue E-V2) rather than through
`-record_gstats TRUE`.

## The four numbers

| statistic | reduction | value | derivation |
|---|---|---|---|
| `(global)` `Ethcoax.Delay (sec)` | mean | 121.05 us | `(1000 + 208) / 1e7 + 2.5e-7`. The 208-bit MAC header includes the 64-bit preamble. The statistic spans the instant the frame is built at the sending MAC to the instant it is decapsulated at the receiving one, so it contains the whole transmission time and exactly one tap-to-tap propagation and no queueing (the medium is free whenever a frame is submitted). |
| `s0.mac` `Ethcoax.Load (bits/sec)` | sum/time | 100 kbit/s | `payload / interval`: what the MAC was handed. |
| `s1.mac` `Ethcoax.Traffic Received (bits/sec)` | sum/time | 100 kbit/s | the same load arriving. s1 receives from s0 alone and the statistic counts the decapsulated payload, so the pair says that nothing is lost and nothing is duplicated. |
| `s0.mac` `Ethcoax.Transmission Attempts` | mean | 1 | the test of the collision-free claim above rather than an assumption about it: any overlap would push it above 1. |

`sim/modules/validate/tests/test_cases.cpp` recomputes all four from the parameters, so the
checked-in `analytic.ref` cannot drift away from the derivation.

## The reference side

All four can be captured, by two different routes (measured 2026-12-10; the first version of this
file said only the delay could be, because `-probe` was believed to abort the run):

* `Ethcoax.Delay (sec)` is registered both locally and globally by the installed coax MAC, so
  `-record_gstats TRUE` collects it under the bare name `Ethcoax.Delay (sec)`;
* the other three are `OPC_STAT_LOCAL` only, and the probe route collects them under
  `<network>.<node>.Ethcoax.<statistic>` - which is where their patterns come from.

One caveat is open: the one probe-collected vector read end to end was a bucket grid (a value every
3 s, empty buckets printed `Undefined`) rather than the raw sample series, so whether these three
reductions apply unchanged on the reference side depends on the probe's capture mode. See
`sim/docs/ethernet.md` issue E-V2 and `sim/docs/validation.md` section 12.

### The scenario to build

None of the shipped example scenarios can stand in for this one (issue E-V1). Measured 2026-12-10:
the example-network directory holds **398** `<project>-<scenario>.nt.m` files, not one of which
uses `ethcoax_station`, `bursty_source` or the `Eth_Coax` link model; the only one that uses the
coax station models at all drives them from the application/profile framework; and the eight that
do drive plain
`ethernet_station`/`ethernet_station_adv` nodes from the raw traffic generator put them on 10BaseT
links into hubs and switches, which is a different MAC, a different statistic group and no tap
geometry. So the scenario has to be built once, in the GUI, inside the VM:

1. a new project and scenario, empty, office scale, with the ethcoax technology enabled;
2. Topology -> Rapid Configuration -> **Bus**, node model `ethcoax_station`, bus link model
   `Eth_Coax`, 4 nodes;
3. the bus link's per-length `delay` set so that two adjacent taps are 250 ns apart (the bus
   pipeline computes propagation as the per-unit delay times the tap distance, so the geometry on
   the canvas matters);
4. each station's `Traffic Generation Parameters` set to a constant 0.01 s interarrival of
   constant 1000-bit packets, with `Start Time` staggered 0.1, 0.1025, 0.105, 0.1075 s - one edit
   applied to the selection, then four start times;
5. each station's `Lowest`/`Highest Destination Address` pinned to its neighbour's address
   (0 -> 1, 1 -> 2, 2 -> 3, 3 -> 2), so every frame travels exactly one tap spacing;
6. save, and copy the project into the directory the simulator's `mod_dirs` points at.

Then set the case's `opnet_scenario` to `<project>-<scenario>` and run
`netlab-validate capture-reference eth-coax-bus-csmacd`. That writes
`sim/validation/reference/eth-coax-bus-csmacd/opnet.ref`, which takes precedence over
`analytic.ref` for the frame delay automatically; nothing else has to change.

The station's own documentation describes its generator as exponentially distributed
interarrivals, so a *constant* interarrival has to be set explicitly rather than relied on - which
is worth checking in the first capture, because a mean delay of 121.05 us against an exponential
offered process would not be exact and the case would come out inconclusive rather than failing.
