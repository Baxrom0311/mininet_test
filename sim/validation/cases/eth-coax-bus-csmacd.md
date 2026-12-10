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
| `duration_s` / `warmup_s` | 100 / 10 | the measurement window [10, 100) s holds 36000 frames, which is plenty for an exact quantity; the warm-up only has to clear the start transient. It also puts a write exactly on the window edge, which this case documents as a known weakness rather than fixes - `sim/docs/validation.md` section 6, "The window edge", and the comment next to `warmup_s`. A case written after this one offsets both ends (10.005 / 100.005). |
| `seeds` | 1, 9001, 17001, ..., 73001 | ten widely separated seeds, the same list on both sides so the replications are paired. The operating point is deterministic, so they are there to *prove* that (all ten come out bit-identical on each side) rather than to average anything; the spacing was once justified by the 2026-12-09 seed-stream check (`sim/docs/validation.md` section 12); that justification is **withdrawn** - evenly separated seeds are what make the reference's first draws a lattice (section 12.1). The list stays because at this operating point every compared number is a constant with zero variance on both sides, which is the argument `seeds_arithmetic_ok` records in the case; a case that compares a random quantity must not copy it. |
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
through the probe route (`-probe <name>`) rather than through `-record_gstats TRUE` - which is
the route this case already uses for three of its four numbers.

## The four numbers

| statistic | reduction | value | derivation |
|---|---|---|---|
| `(global)` `Ethcoax.Delay (sec)` | mean | 121.05 us | `(1000 + 208) / 1e7 + 2.5e-7`. The 208-bit MAC header includes the 64-bit preamble. The statistic spans the instant the frame is built at the sending MAC to the instant it is decapsulated at the receiving one, so it contains the whole transmission time and exactly one tap-to-tap propagation and no queueing (the medium is free whenever a frame is submitted). |
| `s0.mac` `Ethcoax.Load (bits/sec)` | sum/time | 100 kbit/s | `payload / interval`: what the MAC was handed. |
| `s1.mac` `Ethcoax.Traffic Received (bits/sec)` | sum/time | 100 kbit/s | the same load arriving. s1 receives from s0 alone and the statistic counts the decapsulated payload, so the pair says that nothing is lost and nothing is duplicated. |
| `s0.mac` `Ethcoax.Transmission Attempts` | mean | 1 | the test of the collision-free claim above rather than an assumption about it: any overlap would push it above 1. |

`sim/modules/validate/tests/test_cases.cpp` recomputes all four from the parameters, so the
checked-in `analytic.ref` cannot drift away from the derivation - and since 2026-12-10 it also
pins the **captured** file to the case's own seed list, to the probe route and to these same closed
forms per seed, so a renamed or emptied `opnet.ref` cannot silently fall back to theory. The one
band that is not trivially tight, the delay's, is pinned to `2 * ulp(duration_s)` there too.

## The reference side: CAPTURED (2026-12-10)

All four numbers are captured from the reference simulator, from ten runs of a scenario that
exists on its side, and all four agree. The measured table, the band argument and the one real
modelling difference the capture found are in `sim/docs/validation.md` section 6 and
`sim/docs/ethernet.md` section 7; `sim/validation/reference/eth-coax-bus-csmacd/opnet.ref` holds
the numbers and their provenance.

How each one is reached:

* `Ethcoax.Delay (sec)` is the one **global** statistic the installed coax MAC registers, and it
  appears in an export under the bare hierarchical name `Ethcoax.Delay (sec)` with no node path -
  on the probe route as well as under `-record_gstats TRUE`;
* the other three are registered **locally** only, and the probe route reaches them. MEASURED: a
  probe-collected local statistic is named `<subnet>.<node>.<module>.<group>.<statistic>` when the
  probe names a module, so the patterns carry `.mac.` -
  `...s0.mac.Ethcoax.Load (bits/sec)`, `...s1.mac.Ethcoax.Traffic Received (bits/sec)`,
  `...s0.mac.Ethcoax.Transmission Attempts`. The first three patterns were written without the
  module and matched **nothing**; the harness said which pattern came back empty rather than
  yielding a silent zero, and that cost one capture.

The bucket-grid caveat this section used to carry is **withdrawn**. The 101-point grid read on
2026-12-10 was the shipped probe file's own `capture mode` (`bucket/default total/time average`),
not a property of the probe route: `capture mode "normal"`, which our own probe list sets on every
probe, records every sample. So the three reductions are the same arithmetic on both sides.

### The scenario, and how it is rebuilt

None of the shipped example scenarios can stand in for this one (issue E-V1, `sim/docs/ethernet.md`).
Measured 2026-12-10: the example-network directory holds **398** `<project>-<scenario>.nt.m` files,
not one of which uses `ethcoax_station`, `bursty_source` or the `Eth_Coax` link model; the only one
that uses the coax station models at all drives them from the application/profile framework; and
the eight that drive plain `ethernet_station`/`ethernet_station_adv` nodes from the raw traffic
generator put them on 10BaseT links into hubs and switches - a different MAC, a different statistic
group and no tap geometry.

It is **not** built in the GUI. It is written as a program: `nlcoax.em.c`, outside this repository
with the reference tooling in `~/netlab-oracles/opnet/ema/`, writes both the network model and its
probe list straight into the simulator's model directory. The recipe is `sim/docs/validation.md`
section 13 and the case's own `opnet_note`; what the scenario *is*, numerically, is:

* a fixed subnet whose grid unit is **metres**, four `nl_ethcoax_station` nodes at x = 0, 50, 100,
  150 m on one `eth_coax` bus link at 10 Mbit/s whose `delay` is 5e-9 s/m, so two adjacent taps
  are 250 ns apart - the case's `tap_delay_s`; one `eth_tap` per node;
* per node `Lowest` = `Highest Destination Address` = the neighbour's index (0->1, 1->2, 2->3,
  3->2), so every frame travels exactly one tap spacing;
* per node `Traffic Generation Parameters`: Start Time `constant (0.1 + 0.0025 i)`, ON State Time
  `constant (1e+06)`, OFF State Time `constant (0)`, Interarrival Time `constant (0.01)` and
  **Packet Size `constant (125)` - which is 125 BYTES**. That unit is the trap of this whole case:
  the station model's own documentation calls the field a length in bits, and a `Packet Size` of
  1000 produces an 8208-bit frame, not this case's 1208-bit one. 125 bytes = the 1000-bit payload.
  (`nlcoax.em.c` now takes the payload in **bits** on its command line and converts, so the case's
  own `payload_bits` can be passed verbatim; its README records the invocation.)
* a probe list of the same base name, every probe with `capture mode "normal"`.

Two things on the reference side had to be repaired or worked around, both recorded in
`sim/docs/ethernet.md` (E-V4) and in `opnet_note`: the installed `sink` process model is damaged,
so the scenario uses a repaired **copy** of it (`nl_sink`, and `nl_ethcoax_station` =
`ethcoax_station_adv` pointed at it) and the installation is never written to; and the byte-valued
`Packet Size` above.

Re-deriving the numbers needs no VM: `netlab-validate parse-export --case eth-coax-bus-csmacd
--out <file> <the ten staging files>` reproduces every `value` and `sample` line of the checked-in
`opnet.ref` exactly, so a parser fix is re-applied to the old capture for free. A fresh capture is
`netlab-validate capture-reference eth-coax-bus-csmacd`.

The station's own documentation describes its generator as exponentially distributed
interarrivals, so a *constant* interarrival had to be set explicitly rather than relied on. The
capture confirms it was: a mean delay of exactly 1.2105e-4 s to 17 digits is only possible with a
constant offered process and a free medium - with an exponential one the case would have come out
inconclusive rather than failing.
