# wireless module (netlab::wireless)

> **Known disagreements with the reference live in [`reference-findings.md`](reference-findings.md).**
> That register is the list this document defers to: an entry there is open until a pull request
> closes it, and a machine-checked test keeps the declared count honest. Anything this document
> says that the register contradicts, the register wins.

Library `netlab_wireless`, namespace `netlab::wireless`, module dir `sim/modules/wireless`.
Depends on `core`, `kernel`, `packet`, `rng`, `results`, `netaddr`, `netmodel` and `process`.

This file describes what the code provides, what it does not, and where every number in it came
from. Section 9 lists the behavioural facts established from the real install, each with the file
it came from. Section 10 is a numbered list of open items.

## 1. What it is

The 802.11b/g radio layer and its DCF MAC, written the way the rest of this simulator is
written: process models with static `FsmDef` tables and `op_*` KPs on `netlab::process`, a radio
pipeline of independently replaceable named stages, and mobility as a function of simulated time.

| Process model | Module kind | Role |
|---|---|---|
| `wlan_mac` (`WlanMac`) | queue, 1 subqueue | the MAC: DCF, NAV, backoff, ACK, RTS/CTS, fragmentation, beacons, association, relaying |
| `wlan_mac_interface` (`WlanMacInterface`) | processor | generic higher-layer glue: attaches the `wlan_mac_request` ICI downwards, passes indications up |
| `wlan_radio_tx` (`RadioTransmitter`) | processor | one transmitter channel: serialises frames, reports `radio transmitter.busy` |
| `wlan_radio_rx` (`RadioReceiver`) | processor | one receiver channel: segments, noise, SNR, the ecc decision, `received power (W)` |
| `wlan_radio_medium` (`RadioMedium`) | processor | the medium: runs the transmitter-side stages per (tx, rx) pair and posts the two propagated interrupts |

`WlanBuilder` assembles the station node model - MAC, transceivers, the two measured statistic
wires, and either a traffic stack or a named higher-layer model - so a scenario is a few lines:

```cpp
WirelessShared shared;                       // must outlive the network
process::Network net{{.seed = 1}};
register_models(net);
WlanBuilder b{net, shared};
StationOptions o;
o.address = 1; o.position = Position{0, 0, 0}; o.traffic_destination = 2;
auto a = b.add_station("a", o);
```

The module reuses `netmodel`'s radio stage implementations rather than reimplementing the
physics: `netmodel` already had a verified 14-stage pipeline, `friis_power_w`, `band_overlap`,
`sample_bit_errors`, the modulation tables and `Trajectory`. Ten of the fourteen stages are
netmodel's; four are this module's own (section 3).

## 2. The pipeline: stages, order and sides

`StageId` has fourteen values and `stage_order` fixes their evaluation order. The order and the
split between transmitter side and receiver side are MEASURED from the reference's own station
node model (fact 1 and fact 2).

Transmitter side, evaluated once per (transmitter, receiver channel) pair when a transmission
starts:

| # | Stage | What it must write | Owner |
|---|---|---|---|
| 0 | `RxGroup` | which receiver channels this transmitter can reach at all | this module |
| 1 | `TxDel` | `tx_delay`: how long the frame occupies the transmitter | netmodel |
| 2 | `Closure` | `closure`: whether a path exists; false ends the evaluation | netmodel |
| 3 | `ChanMatch` | `match`: Valid, Noise or Ignore; Ignore ends the evaluation | this module |
| 4 | `TaGain` | `tx_gain_db` from the transmitter's antenna pattern | this module |
| 5 | `PropDel` | `prop_delay` and `end_prop_delay` | netmodel |

Receiver side, evaluated per reception and then per segment of it:

| # | Stage | What it must write | Owner |
|---|---|---|---|
| 6 | `RaGain` | `rx_gain_db` from the receiver's antenna pattern | this module |
| 7 | `Power` | `rcvd_power_w` | netmodel |
| 8 | `BkgNoise` | `bkg_noise_w` | netmodel |
| 9 | `INoise` | nothing by default; the hook that may rescale or floor `noise_accum_w` | netmodel |
| 10 | `Snr` | `snr_db` | netmodel |
| 11 | `Ber` | `ber` from the modulation curve | netmodel |
| 12 | `Error` | `num_errors` over the bits the segment carries | netmodel |
| 13 | `Ecc` | `accept`: whether the frame survives | this module |

Both antenna-gain stages are `NONE` in the reference's WLAN station, which is the measured fact;
this module supplies real stages there instead, because a pattern hook that does not exist cannot
be used, and they reduce to 0 dB when no pattern is mounted.

A stage is a `std::function<void(TransmissionData&, const StageContext&)>`. `RadioPipeline::replace`
takes a `StageId` or a stage name and refuses an empty stage, an unknown name, and the name
`rxgroup` (the group stage has a different signature and `set_rxgroup` replaces it). The four
phase runners - `run_txdel`, `run_tx_side`, `run_rx_prologue`, `run_segment`, `run_ecc` - are what
the medium and the receiver call, so no caller has to know the order.

### 2.1 The default stages' contracts

* **RxGroup** filters every receiver channel in the network by the criteria of fact 3: same-node
  include or exclude (shipped default: include), a distance threshold, a free-space pathloss
  threshold, and whether the two are ANDed or ORed. The result is sorted by `ChannelRef`, so it
  never depends on container order.
* **TxDel** is `bits / rate` in picoseconds, exactly; 1024 bits at 1 Mbit/s is 1 024 000 000 ps.
* **Closure** is planar range: a path exists when the distance is within `max_range_m`. Line of
  sight over a curved earth is a flag that is not implemented (open item 3).
* **ChanMatch** is netmodel's band and rate comparison, with one addition of this module's: a
  receiver of the TRANSMITTING node is always `Noise` and never `Valid`. A half-duplex radio
  cannot decode while its own transmitter drives the antenna. The reception still carries its
  power, which is what makes a station's own transmission appear in its carrier sense - and is
  why the receiver group includes same-node receivers at all. Without this every station set its
  own NAV from its own frame. [INFERRED: the reference's stage is compiled into its kernel, so
  only the consequence could be observed.]
* **TaGain / RaGain** look up the mounted `AntennaPattern` by nearest great-circle direction and
  return its gain in dB; with no pattern mounted, 0 dB. Patterns are data: `from_points`,
  `isotropic()` and `sector(peak, beamwidth, sidelobe)`.
* **Power** is Friis: `P_t * G_t * G_r * (lambda / 4 pi d)^2`. At 5 mW and 2.412 GHz that is
  4.891443880259642e-09 W at 10 m, 4.891443880259643e-11 W at 100 m and 5.434937644732937e-12 W
  at 300 m; the free-space loss is 40.09532929124565 dB at 1 m and 6.020599913279624 dB per
  doubling.
* **BkgNoise** is thermal: `k T B F`. At 290 K over 22 MHz with a 1.0 noise figure the floor is
  8.798042e-14 W.
* **INoise** does nothing. `RadioReceiver` is what sums the other receptions' powers at this
  receiver into `noise_accum_w` before the segment chain runs, because it is the only party that
  knows what else is in progress; the stage is the documented hook where a model could rescale
  or floor that number, and the default leaves it alone.
* **Snr** is `10 log10(signal / (background + interference))`. 47.45051044335249 dB at 10 m,
  27.450510443352492 dB at 100 m, 17.908085348959247 dB at 300 m with the figures above.
* **Ber** is the modulation curve's value at that SNR. The WLAN default modulation is `dpsk`
  (fact 4), not the kernel's `bpsk`.
* **Error** draws a binomial count over the bits the segment carries, from the receiver's own
  RNG stream.
* **Ecc** accepts when the match is Valid, the node has not failed, the received power is at or
  above the reception threshold, and the actual bit error ratio is within the channel's
  `ecc_threshold`. The reception threshold is the RECEIVER's own: the reference copies each MAC's
  `"Packet Reception-Power Threshold"` into its receiver channel's state (fact 7), so
  `PipelineDefaults::rx_power_threshold_of` is a per-receiver lookup that `WirelessShared`
  installs over its radio registry and `WlanBuilder` fills from each station's attribute.
  `PipelineDefaults::rx_power_threshold_w` is only the fallback for a receiver the lookup does
  not know.
* **Ecc's verdict leaves the stage in the frame.** Both WLAN formats declare an `Accept` field
  whose measured purpose is exactly this (fact 32), and the receiver hands a reception it locked
  on to UP THE STACK either way, with the field cleared when it could not be decoded. That is
  what lets the MAC know a reception failed, which is what the EIFS depends on. A reception
  whose match is only Noise - a foreign channel, or this node's own transmitter - was never
  locked on to and is destroyed at the receiver.

## 3. The medium, and how carrier sense was kept honest

The owner's record notes open defect **E-V6** in `sim/docs/ethernet.md`: two Ethernet stations
that defer to the same frame collide far less often than in the reference, because the bus medium
signals carrier through its per-tap busy statistic **with no propagation delay**, so a carrier
that arrives exactly when a deference expires wins the tie and the collision never happens.

This module does not inherit that, and the reason is structural rather than a rule somewhere in
the MAC. `RadioMedium` has no write access to any receiver's state or statistics. The only thing
it can do for a receiver is post two remote interrupts:

* one at `start_tx + prop_delay`, when the first bit arrives;
* one at `start_tx + tx_delay + end_prop_delay`, when the last bit arrives.

`RadioReceiver` owns everything else: it is the only module that touches the receiver's active
set, its accumulated noise and its `received power (W)` statistic. A receiver's power therefore
cannot rise before the signal has travelled, because nothing at that receiver runs until the
interrupt the medium posted at the propagated time. A station closer to the transmitter senses
the carrier strictly earlier than one further away, with no ordering rule to get right.

`test_medium.cpp` measures it: with a transmitter at the origin, a station at 300 m sees its
power rise 1 000 692 ps after the transmitter's own busy statistic rises, and a station at
3000 m sees it 10 006 923 ps after - nine microseconds later, which in 802.11b is almost half a
slot time. The transmitter's own busy statistic rises strictly before either.

The MAC side is checked too, and more sharply. `test_dcf.cpp` collects every transmission in a
saturated ten-station BSS and classifies every overlap: either the two starts are within a
microsecond of each other (two stations chose the same slot, the only way a correct DCF station
can collide) or one began while the other was already on the air at it. The second count is
asserted to be **zero**, with no tolerance, at 2, 5 and 10 stations.

## 4. The MAC

Nine states, 20 transitions, in the reference's own state names (fact 23): INIT, BSS_INIT, IDLE,
DEFER, BKOFF_NEEDED, BACKOFF, TRANSMIT, FRM_END, WAIT_FOR_RESPONSE.

### 4.1 Timing, all derived from the measured per-technology table (fact 5)

`difs = sifs + 2 * slot`, `pifs = sifs + slot`,
`eifs = difs + sifs + air_time(ACK at the minimum mandatory rate)` (fact 18). For 802.11b DSSS
that gives slot 20 us, SIFS 10 us, DIFS 50 us, PIFS 30 us and EIFS 364 us; for FHSS DIFS is
128 us and for 11a OFDM it is 34 us. `test_phy.cpp` pins every constant and every derivation.

Air time is `plcp + bits / rate`, plus the 802.11g signal extension when the rate is above
5.5 Mbit/s and not 11 Mbit/s (fact 20). A 1023-octet MSDU at 11 Mbit/s behind a long preamble is
192 us + 8408 / 11e6 = 956 363 636 ps, measured off the transmitter's busy statistic to the
picosecond.

### 4.2 Carrier sense, deference and backoff

Physical carrier sense reads the receiver's `received power (W)` through the measured statistic
wire and compares it with the threshold from the `"Packet Reception-Power Threshold"` attribute,
converted from dBm as `pow(10, dBm/10)/1000` (fact 7). Virtual carrier sense is the NAV, an
absolute time; a station must also wait an interframe space after it (fact 24).

The reference also sets that wire's `"high threshold trigger"` to the same number, so its MAC is
interrupted only when the power crosses the threshold. **This module does not**, and cannot
usefully: `process`'s statwire triggers are OR'd, so adding a high threshold to the default
rising and falling edges changes nothing, and replacing them with it would hide the falling edge
the MAC needs to start its idleness clock. The wire here therefore fires on every write and the
MAC recomputes `busy` from the value, which reaches the same decisions by a different route.
Recorded because it is a difference, not because it changes an answer.

**Deference after a reception that could not be decoded is an EIFS, not a DIFS** (802.11 9.2.3.4,
and fact 32). The receiver hands an undecodable frame up with `Accept` cleared; the MAC counts it
(`bad_frames()`), sets its EIFS flag, and pushes the NAV out to `rcv_idle + EIFS - DIFS` so that
the `nav + DIFS` term of the deference target carries the EIFS even after the flag is consumed -
which is the device the reference uses for it. An error-free reception during the EIFS ends it.
On 802.11b DSSS that is 364 us where a DIFS is 50 us, so a collision is expensive, and section
6.1 records what that costs against Bianchi.

A response - an ACK, a CTS, or the frame that follows a CTS - goes out at an explicit due time of
`(end of the frame that caused it) + SIFS`, and not off the idleness clock. The idleness clock
cannot serve: the medium is still busy at the instant the frame is handed to the MAC, because the
packet is delivered at the end of the reception and the power falls immediately after. Measured:
the ACK leaves exactly 10 000 000 ps after the data frame's last bit arrives.

The backoff is `floor(op_dist_uniform(cw + 1))` slots, drawn from the process's own stream.
`Wireless Lan.Backoff Slots (slots)` records the slot count of EVERY arming of the timer, a
resume of a frozen backoff included, because in the reference the statistic write sits beside
the timer rather than inside the branch that draws (fact 14). It is therefore **not** a sample
of the uniform distribution; `WlanMac::drawn_backoffs()` is, and that is what the distribution
test reads. A freeze keeps
`ceil(remaining / slot_time)`, so a partly elapsed slot is kept whole and the station never gains
time. The window grows as `min(2 * cw + 1, cw_max)`: 31, 63, 127, ..., 1023 for DSSS.

Two things about the backoff are worth stating because they were bugs:

* A station whose medium has been idle for a DIFS when the frame arrives transmits at once and
  draws no backoff at all. That is correct DCF. The backoff distribution therefore has to be
  measured from a *saturated* station, where the mandatory post-transmission backoff applies.
* The backoff counter only runs while the medium is idle. BACKOFF arms its timer only when the
  medium is idle, and a frozen backoff is marked with a flag of its own rather than inferred from
  "no timer armed" - because the transition condition is evaluated after the exit executive that
  freezes, so a condition written on the timer sees the freeze already undone. Getting this wrong
  starved one station completely while every aggregate number still looked plausible (open
  item 11 records how it was found).

### 4.3 Fragmentation and RTS/CTS

Both thresholds are attributes in OCTETS which the model multiplies by 8, with -1 ("None") as the
sentinel (facts 29 and 30). **-1 is the only non-positive value either may take.** A zero
threshold is not "None": it makes every MSDU exceed it, and the fragment count is
`MSDU size / threshold`, so a zero fragmentation threshold is a division by zero. The
reference's attribute range does not admit it; `read_attributes` refuses it out loud and treats
it as None.

Neither threshold applies to a broadcast MSDU **here**. The reference's own condition is
"unicast destination OR a non-AP station in a BSS", because such a station sends even a broadcast
MSDU to its access point - a unicast MAC destination that acknowledges it. This module puts a
broadcast MSDU straight onto the air in every role, so it exempts it in every role. The two
agree for an ad-hoc station and for an access point and differ for a BSS member's broadcast:
open item 14.

* The **fragmentation** threshold is compared against the MSDU's own size; the MAC header is not
  counted. `num = size / thr`, `remainder = size - num * thr`; a non-zero remainder adds one more
  fragment and a zero remainder makes the last fragment a full one. Each fragment but the last
  carries exactly the threshold in bits, and the 224-bit header goes on top. At most 16 fragments,
  because the fragment number is 4 bits.
* **Reassembly** keeps one buffer per source, and that buffer belongs to exactly one MSDU. It is
  thrown away - `reassembly_discards()` counts it - when a fragment number 0 arrives (a new MSDU
  has started, so whatever is held can never be completed), when the sequence number changes,
  when the fragment numbers skip, and when it has been held longer than `"Max Receive Lifetime"`
  (fact 34). Fragment 0 carries the real MSDU with its abstract size cut to that fragment's
  share, so completing the MSDU has to put the MSDU's own size back explicitly: simply clearing
  the override restores the packet's RECORD size, which for a format-less MSDU from a traffic
  source is zero.
* The **RTS** threshold is compared against `(MSDU size + 224)`, the whole MSDU's and not the
  fragment's.
* A failed RTS, or a failed data frame that did not require RTS, counts against the **short**
  retry limit; only an RTS-protected data frame counts against the **long** one (fact 31).

Duration fields are 16 bits of whole microseconds, as in the standard, and this model rounds a
reservation **up** so it never under-reserves. A CTS answering an RTS for a 2046-octet frame at
11 Mbit/s carries 2 025 000 000 ps where the exact figure is 2 024.3636 us.

### 4.4 Statistics

Local statistics are under `"Wireless Lan."` and the seven globals under `"Wireless LAN."`; the
capitalisation genuinely differs and is measured (fact 21). Load is an impulse-then-zero written
when the MSDU arrives from the higher layer; Throughput is the same at the receiver on delivery
(fact 12). Delay is `now - the stamp the sending MAC put on the packet` (fact 13). Media Access
Delay is written once per MSDU, when fragment number 0 first goes out, and not once per retry
(fact 15). Retransmission Attempts is `short + long` on success (fact 16).

An access point keeps the ORIGINAL sender's stamp on a relayed MSDU, so the Delay the far station
writes measures both hops.

## 5. Determinism

`test_determinism.cpp` builds a fingerprint of everything observable - every sample of every
statistic the module writes, with its exact picosecond and the exact bit pattern of its value,
every MAC counter, every global statistic and the medium's counters - and compares it byte for
byte across 1, 2 and 4 partitions times 1 and 4 threads, for four scenarios: contended ad-hoc,
RTS/CTS with fragmentation, an infrastructure BSS with beacons and relaying, and every node in
motion. A fifth test checks the fingerprint is sensitive at all: two seeds differ, the same seed
twice does not.

`test_determinism_review.cpp` (added by the determinism review) sweeps further: **1, 2, 4 and 8
partitions against 1, 2, 4 and 8 threads - sixteen configurations - twice over**, once on the
largest scenario in the module (eight stations, all in motion, RTS/CTS and fragmentation) and once
on an infrastructure BSS, and its fingerprint covers **every statistic the module registers**: all
twenty-five local MAC statistics, all four radio statistics, all seven `Wireless LAN` globals, the
`Traffic Sink` globals of the non-radio load, every MAC's whole sequence of drawn backoffs, every
receiver's accept/reject split and every transmitter's frame count. It also pins that the order
the configurations run in changes nothing, and that adding a silent station behind an existing one
leaves the existing one's draws untouched - the per-stream isolation the house rule asks for.
All sixteen configurations are byte-identical in both scenarios.

Per-stream isolation is pinned on both sides of the module. The MAC draws its backoff from
`op_dist_uniform`, i.e. its own process stream keyed by node and module id, so a station added
after another cannot move it. The receiver draws its bit errors from
`WirelessShared::rx_rng(radio)`, keyed by the receiver's registration index: a second listener at
the same range, drawing just as often, leaves the first listener's accept/reject split exactly
where it was (112 accepted of 450 either way). That test was verified against a deliberately
broken build in which `rx_rng` returned one shared generator - which it catches, 132/318 against
122/328 - because an invariance test that cannot fail proves nothing. Bit identity is claimed for
one platform only; see open item 19 for how far it reaches and what was measured about it.

What that sweep can and cannot show must be stated plainly. **Every radio node shares the
medium's partition**, for netmodel's own reason: the medium holds the receiver groups and
evaluates propagation delay against positions that change continuously, so splitting it would
need a lookahead no conservative window can give. The radio models now *check* this at INIT and
report it rather than failing silently (the transmitter reaches the medium with a forced remote
interrupt, which the kernel refuses across a boundary without saying so at the call site). A
wireless network on its own therefore leaves the other partitions empty, and a partition-count
sweep over it proves nothing.

Both determinism tests add filler `simple_source`/`sink` pairs to fix that, and **the shape of
that load is the whole point**. The first version put each source and its sink in the SAME node,
which gave the network no cross-partition link at all: no message ever crossed a partition, so
the sweep never touched the outbox, the message handover, the remote-handle table or the
cross-partition cancellation rule, and the seven `Wireless LAN` globals the fingerprint compared
were all written in partition 0. MEASURED with the review's cost harness, three filler pairs over
a 0.5 s run: with both ends in one node `Simulation::min_cross_lookahead()` is `SimTime::max()` at
1, 2, 4 and 8 partitions; with the pair split over two nodes it is the declared 1 ms at 2, 4 and
8 partitions. (The window count is 4752 either way, because `NetworkConfig::end_lookahead`
defaults to 0 - see below - so the lockstep cap, not the links, was cutting the windows.) Each
pair is now split; both tests assert that `min_cross_lookahead()` is exactly the declared delay,
that more than one window ran, and that `late_cancels()` stayed 0, and the fillers' own globals
are in the fingerprint, so the several-partition merge is actually compared.

**And every partition sweep in this project runs in lockstep unless it says otherwise.**
`NetworkConfig::end_lookahead` defaults to 0, which makes the kernel's `Config::max_run_ahead` 0,
which means no partition may execute an event later than the earliest event still unexecuted
anywhere: the partitions walk the simulated time line together and a YAWNS window is one timestamp
wide. A sweep run that way cannot catch the reordering the conservative algorithm exists to
prevent. `test_determinism_review.cpp` therefore runs the sweep a third time with the cap raised to
the filler links' 1 ms lookahead, and the answer is still the same bytes. MEASURED, 6 stations over
0.6 s at 4 partitions and 4 threads: **15 511 windows with the cap at 0 against 480 with it at
1 ms**, a factor of 32 - so the windows really are wider and the partitions really are not in
lockstep. Note that `Simulation::observed_run_ahead()` is *not* a usable probe for this topology
and the review wasted a test on finding out: no partition here has an inbound cross-partition
chain, so every partition gets the same window bound `Tmin + cap` and has reached it by the next
boundary, which leaves that high-water mark at zero however wide the windows are.

The window structure the sweep walks through is worth seeing in full. MEASURED, 6 stations with
the four split filler pairs, 0.6 s:

| stations, time | partitions | run-ahead cap | events executed | windows | events per window |
|---|---|---|---|---|---|
| 6, 0.6 s | 1 | 0 or 1 ms | 6 234 | 1 | 6 234 |
| 6, 0.6 s | 2, 4, 8 | 0 (lockstep) | 14 289 | 9 237 | 1.5 |
| 6, 0.6 s | 2, 4, 8 | 1 ms | 14 289 | 484 | 29.5 |
| 8, 1.0 s | 1 | 0 or 1 ms | 14 488 | 1 | 14 488 |
| 8, 1.0 s | 2, 4, 8 | 0 (lockstep) | 28 801 | 16 958 | 1.7 |
| 8, 1.0 s | 2, 4, 8 | 1 ms | 28 801 | 868 | 33.2 |

Four things fall out of that. The **event count is identical** at 2, 4 and 8 partitions and in
both run-ahead modes, which is an independent check that the work done does not depend on the
partitioning - the fingerprint says the same about the results. The single-partition run executes
the whole run in **one** window and the lockstep runs in **9 237** and **16 958**, four orders of
magnitude apart, and the answers still match byte for byte. A single partition ignores
`end_lookahead` entirely, as it must: there is no cross-partition constraint for the cap to relax.
And `kernel::Config::max_events_per_window` (8 192) **did not cut any of these runs** - the
8-station single-partition run executed 14 488 events in one window, well past the cap - so
whatever that setting governs, this sweep does not exercise it. (That was an inference the review
wrote down and then measured; the measurement contradicted it.)

**No radio traffic crosses a partition boundary in any of these runs, because the module cannot
make it**; that is open item 1.

Mobility does not threaten determinism because a position is a pure function of simulated time:
`Trajectory::at(t, start)` is linear within a segment, clamped at both ends, and independent of
the order it is asked in. `test_mobility.cpp` pins that directly and then pins its consequence - a
node receding at 300 m/s shows flight times of 1 000 692, 2 001 385, 3 002 077, 4 002 769 and
5 003 461 ps on five successive frames, each `d / 299 792 458` rounded to the nearest picosecond
per distance.

The lookahead interaction: a moving node changes the propagation delay between itself and every
other node, so the minimum delay across a partition boundary - which is what `max_run_ahead`
would have to be safe for - changes during the run. A single radio partition makes the question
moot, which is why that restriction exists rather than being a convenience.

## 6. Tests (`netlab_wireless_tests`)

**On the merged tree: 80 test cases, 16 638 assertions, all passing** - the builder's suite
plus both reviews' own, measured after the two reviews were merged into the trunk (GCC,
`RelWithDebInfo`, 11 December 2026).

The three-configuration table below was measured by the determinism review ON ITS OWN
BRANCH, before that merge, which is why its counts are the smaller 66 cases and 12 088
assertions. The wall-clock, memory and race findings are what it is here for, and those do not
change with the extra cases; the counts are left as measured rather than restated, because
nobody has re-run Clang and TSAN on the merged tree.

**66 test cases, 12 088 assertions, all passing under all three configurations the house rules
ask for.** MEASURED at the review's final revision on the shared build machine (32 cores, every
build at `-O0` because the project sets no `CMAKE_BUILD_TYPE`):

| configuration | wall | peak resident | result |
|---|---|---|---|
| GCC 15 + ASan/UBSan | 247 s | 600 MB | 12 088 assertions in 66 cases, 0 failed |
| Clang 21 + ASan/UBSan | 179 s | 555 MB | 12 088 assertions in 66 cases, 0 failed |
| GCC 15 + TSAN (`-DNETLAB_SANITIZE=OFF -DNETLAB_TSAN=ON`) | 547 s | 167 MB | 12 088 assertions in 66 cases, 0 failed, **no data race reported** |

The whole 30-suite `ctest` passes in each of the three: 30/30 in 1418 s (GCC), 1136 s (Clang) and
2440 s (TSAN). Earlier measurements of the same suite on a machine carrying three sibling agents'
builds gave 453 s, 396 s and 681 s - the same tests, two to three times the wall time, which is
why the figures here say when they were taken. The determinism sweeps dominate the cost: the
review's three sixteen-configuration sweeps take 51.0 s, 30.6 s and 20.8 s, and the builder's
four take 29.7 s, 27.0 s, 26.9 s and 21.5 s.

| File | What it establishes |
|---|---|
| `test_pipeline.cpp` | stage set, order and sides; replaceability by name and its refusals; hand-computed free-space loss, Friis power, noise floor, SNR, DPSK error counts; the ecc acceptance matrix; closure and channel-match early exits; propagation delay at both ends; receiver-group thresholds and sortedness |
| `test_antenna.cpp` | isotropic 0 dB; direction geometry including coincident points; table validation; nearest-direction lookup with azimuth wrap; orientation; the sector pattern; both gain stages through the pipeline |
| `test_phy.cpp` | every measured PHY constant and every derivation; frame and PLCP sizes; the 802.11b channel plan; air time including the `11 * 192 - 57 = 2055` case the reference documents; frame-type codes; statistic and attribute names |
| `test_medium.cpp` | a two-node link and its ACK; the distance cliff, measured and explained; carrier sensed only after propagation; a receiver outside closure never reached; two overlapping transmissions destroying each other |
| `test_dcf.cpp` | the backoff distribution (1565 DRAWN values over 0..31, chi-square under the 99.9% critical value; the statistic itself is a different series, fact 14); binary exponential growth; the interframe spaces off the air; fragmentation and reassembly; saturated throughput against Bianchi; zero mid-frame transmission starts |
| `test_hidden_terminal.cpp` | the senders proved hidden; RTS/CTS lifting the success rate from 0.462 to 0.995; fairness between the two senders; the light-load case where the handshake is only overhead; the CTS reservation to the picosecond |
| `test_bss.cpp` | beacons on their interval; association and relaying; two BSSs on one channel; the ICI contract the existing `ip` and `arp` modules rely on; the retry-threshold drop statistics |
| `test_mobility.cpp` | the trajectory as a function of time; the link lost and gained through the measured cliff; the propagation delay following the node |
| `test_determinism.cpp` | the fingerprint invariant over partitions and threads, with cross-partition load |
| `test_review_fidelity.cpp` | the eight defects the fidelity review of this branch found, each pinned against the reference fact that settles it: the EIFS after an undecodable reception, measured off the air; the indication's `src_addr` and `protocol_type`, direct and relayed; reassembly staleness and the MSDU's restored size; a refused zero threshold; the per-receiver reception-power threshold; `Accept` against the association bit; the whole-frame air-time charge; the backoff statistic's shape; a 1e300 antenna boresight; a zero-length run and a station nobody can hear |

### 6.0 What was actually built and run, and when

Measured on this branch (`sim/wireless-review-fidelity`), 11 December 2026, each build in its own
fresh directory so the warning count is a from-scratch count and not an incremental one:

| Build | Result |
|---|---|
| GCC 14, `-Werror` with ASan and UBSan, from scratch | 752/752 targets, **0 warnings**; `ctest` 30/30 suites pass |
| Clang, `-Werror` with ASan and UBSan, from scratch | 752/752 targets, **0 warnings**; `ctest` 30/30 suites pass |
| GCC, `NETLAB_SANITIZE=OFF NETLAB_TSAN=ON`, from scratch | 0 warnings; the wireless suite and the kernel suite both pass with **0 ThreadSanitizer reports** |

`netlab_wireless_tests` itself: 66 cases, 16 166 assertions under GCC, 16 176 under TSAN (the
difference is the TSAN build's own partition sweep), 190 s under Clang and 366 s under GCC with
three other builds competing for the machine. The kernel suite under TSAN is 73 cases and
235 741 assertions. ASan's leak detector is on in the first two rows, and the reassembly test
deliberately ends a run with fragments still held in a reassembly buffer, so nothing leaks on
teardown either.
| `test_determinism.cpp` | the fingerprint invariant over partitions and threads, with real cross-partition load (`min_cross_lookahead`, `windows_executed` and `late_cancels` asserted) |
| `test_determinism_review.cpp` | the same invariant over 1/2/4/8 partitions by 1/2/4/8 threads on the largest scenario and on a BSS, over every statistic the module registers; the same again with the run-ahead cap raised so the partitions leave lockstep, and the window counts that prove they do; order independence; per-stream isolation; a one-ulp perturbation of `ber` absorbed; the receiver group frozen at the first transmission; a radio in the wrong partition reported rather than silently dropped; a `WirelessShared` refused for a second run |

### 6.1 Saturated throughput against the published analysis

Bianchi's saturation analysis (IEEE JSAC 18(3), 2000, equations 7, 9 and 15) for basic access
with W = 32 and m = 7, solved numerically, predicts a share of the collision-free ceiling of
0.871 at 2 stations, 0.877 at 5 and 0.844 at 10, with collision probabilities 0.057, 0.178 and
0.287. The ceiling itself is one 1023-octet payload per
`T_data + SIFS + T_ack + DIFS = 1320.3636 us`, i.e. 6.198 Mbit/s.

This model measures **0.8596, 0.8417 and 0.8081** (GCC, 11 December 2026, printed by the test
itself: run it with `-s`). Every point is inside the test's four-point band, and the trend is
monotonically down where the analysis has a slight rise from two stations to five. The agreement
is the test's point, and it was not there until the backoff freeze bug was fixed: before that,
the same test read 0.969, 0.543 and 0.530, which looks like a plausible degradation curve and is
nothing of the kind. Comparing against a published analysis is what caught the bug.

The three numbers moved when the fidelity review made the EIFS real. Before it they were 0.860,
0.869 and 0.847; the EIFS costs 364 us instead of a DIFS's 50 us after every collision, which at
ten stations with 256 simultaneous starts in a four-second run is most of the 3.9 points the
ten-station figure lost. The test's band was deliberately NOT widened: at ten stations the model
now sits 0.036 below the analysis against a 0.040 band, so **this is the test with the least
headroom on the branch**, and a change that makes a collision costlier still will break it.

That gap used to be explained here as the approximation showing rather than a defect, on the
grounds that the analysis charges `T_data + DIFS` for a collision where the standard charges an
EIFS. **An independent oracle run on 19 December 2026 refutes that explanation for one of the
three points.** ns-3.46, driven over the same scenario and compared on each model's own
two-station point so that every absolute timing difference cancels, reproduces the analysis to
within 0.2 percentage points at every station count - including the rise from two stations to
five, which it has and this model does not:

| step | ns-3.46 | Bianchi | this model |
|---|---|---|---|
| 2 -> 5 stations | **+0.63 %** | **+0.69 %** | **-2.07 %** |
| 5 -> 10 stations | -3.53 % | -3.76 % | -4.00 % |
| 2 -> 10 stations | -2.91 % | -3.10 % | -5.99 % |

So the five-to-ten slope agrees with both references and the per-collision cost is not what is
wrong. The two-to-five step is, and it is wrong in **sign**, not in size. The collision cost
cannot account for a wrong sign either: the analysis charges no EIFS at all and ns-3 charges one
of 263 us, and the rise is the same size in both, so a 364 us EIFS is not what inverts it.

The oracle does not by itself say which mechanism is at fault, so `test_dcf.cpp` was given the
measurement that does. It now groups transmissions starting in the same slot into collision
**events** and reports the probability over attempts, against the analysis's own 0.057, 0.178 and
0.287. The older counter could not: it charged a three-station collision two overlapping pairs, so
summing it over-counted attempts. Measured, on the same run:

| stations | measured p | analysis p | ratio |
|---|---|---|---|
| 2 | 0.0552 | 0.057 | 0.968 |
| 5 | **0.1930** | **0.178** | **1.084** |
| 10 | 0.2825 | 0.287 | 0.984 |

**The five-station point is the outlier here too, and in the direction that explains the
throughput.** Feeding each measured `p` back through the analysis's own throughput equation with
this model's timings and `T_c = T_data + EIFS` reproduces the measured throughput to within 0.4 %,
1.4 % and 0.8 % - so the per-collision cost accounting is right, and what is wrong is that five
stations collide about 8 % more often here than they should. Findings W1 and W7 are the entries
that can do that: both are about the backoff, and W7 - the missing tie-break that lets a backoff
expiring into a reception win - is VERIFIED.

The oracle does **not** close open item 2: ns-3 is a third-party simulator and not the reference,
and no statistic of this module has yet been compared with the reference's. What it closes is the
question of whether the shape of our degradation curve could be taken on trust. It could not.
`~/netlab-oracles/ns3/wlan-dcf-saturation/` holds the driver, the recipe, the ten-seed run and the
one parameter the two models cannot be made to agree on; `sim/docs/validation.md` section 30
carries the method. Open item 13 records the EIFS difference.

## 7. Integration

The MAC reads `dest_addr` and `protocol_type` from whatever request ICI arrives, so both
`wlan_mac_request` (registered with the measured field set, fact 11) and the `ip` module's
`ip_mac_req` work, and it indicates upward with `eth_mac_ind`, which `ip` and `arp` already read.
`wlan_mac_ind` is registered beside `eth_mac_ind` with its measured fields, for a model file that
names it.

Both of the indication's identifying fields are real. `src_addr` is the address of the station
the MSDU came FROM - across a relay that is the originating station, not the access point that
forwarded it - and `protocol_type` is the number the sending higher layer declared (fact 33).
That matters for more than tidiness: `arp` demultiplexes on `protocol_type` and learns a
neighbour's hardware address from `src_addr`, so an indication carrying -1 and 0 would have made
the claim below false while every test still passed. The review on
`sim/wireless-review-fidelity` found exactly that; `test_review_fidelity.cpp` now asserts the
values end to end and across a relay, which is what `test_bss.cpp`'s field-set assertions did
not.

So the existing IP stack runs over 802.11 with no change to it. This is a deliberate
compatibility choice rather than a copy of the reference's wiring, and it is the reason
`test_bss.cpp` asserts the ICI contract rather than running IP end to end: the end-to-end run
belongs in a binary that links the `ip` module (open item 7).

### 7.1 Air time charged for the whole frame

The reference charges only the preamble as bits, through a 57-bit `PLCP_Preamble_and_Header`
field plus a bulk-size correction (fact 10). This module charges the whole frame's air time as
bits at the channel rate. The difference shows up for a control frame sent at 1 Mbit/s on an
11 Mbit/s channel: 3344 bits here, where the reference's preamble-only correction does not cover
the body's rate difference. That is a deliberate improvement and `test_phy.cpp` pins both the
reference's documented case and this one.

## 8. Not implemented

Stated as plainly as what is.

* **No PCF.** No contention-free period, no point coordinator, no CF-Poll, no beacon CFP
  parameters. The measured attribute names for them exist in `attr::` and nothing reads them.
* **No 802.11e.** No QoS, no access categories, no TXOP, no block ack. The `QoS Control` field is
  declared in the frame format (as the reference declares it, 16 bits) and is never set; the
  measured BAR and BA frame sizes and type codes are in `constants.hpp` and nothing sends them.
* **No 802.11n.** No aggregation, no MIMO, no HT rates.
* **No scanning or roaming.** A station takes its BSS identifier from its attribute and
  associates with the first access point it hears a beacon from in that BSS. There is no probe
  request, no channel scan, no reassociation and no `"Roaming Capability"` behaviour. The SCAN
  state the reference's FSM has is not present.
* **The association exchange is not the reference's.** The association bit's value (0x01) is
  measured, but the association frame's body encoding was not established, so this module sends a
  minimal Action frame instead of a real association request and response. A capture would be
  needed to make it the same bytes.
* **Antenna patterns are nearest-neighbour, not interpolated.** `gain_db` returns the gain of the
  nearest tabulated direction by great-circle angle, with ties broken by table order. It is
  deterministic and it is not smooth.
* **Closure is planar range only.** `earth_line_of_sight` is a flag in `PipelineDefaults` that
  nothing reads. No terrain, no diffraction, no multipath, no fading, no shadowing - the path loss
  is free space and nothing else.
* **One radio medium per network**, and every radio node in its partition (section 5).
* **An access point relays only over the air.** A data frame whose final address (address 3) is
  not the access point itself is put back on the air for that address, whatever it is. There is
  no portal: a frame for a station that is not in this BSS is not handed up to the access
  point's own higher layer to be bridged or routed, it is transmitted and then dropped when
  nothing acknowledges it. An access point that has to reach a wired network needs that path,
  and it is not here.
* **No CLI or model-file support.** A wireless scenario has to be built in C++ through
  `WlanBuilder`. There is no `.nlm` node-model support and no CLI verb, so the module cannot yet
  be driven from a scenario file like the `ethernet` or `ip` modules can.
* **Not compared against the reference simulator.** A run WAS attempted: three probe requests
  were queued to the shared Windows VM through `~/bin/winrun` and none was consumed - the
  queue directory held unprocessed requests from other agents too, so the VM's poller was not
  running during this session. There is therefore no `validation.md` section for this module and
  no reference number for any statistic.
  Everything in this document is measured either from this model or from the installed model
  files; the saturation comparison is against a published analysis, not against the reference.
* **The radio KPs are still stubs.** `op_radio_txch_rxgroup_get/set`, `op_tbl_modulation_get`,
  `op_tbl_pat_gain`, `op_ima_obj_pos_get` and `op_ima_obj_pos_notification_register` are declared
  unimplemented in the `process` module and this module does not use them; it calls its own C++
  interfaces instead. The same is true of every `op_sar_*` KP, which is why fragmentation is
  implemented inside the MAC rather than through the segmentation-and-reassembly KPs the
  reference uses. The `process` module was deliberately left untouched.
* **A collision costs more here than Bianchi charges**, and that is a real difference even though
  it no longer shows in the throughput. A station waits out the ACK timeout and then an EIFS;
  the analysis charges `T_data + DIFS`. The analysis is the approximation, but neither is the
  reference simulator.

## 9. The behavioural facts, and where each came from

All MEASURED read-only from the installed model files under `~/opnet_std/std`; no file from there
is in this repository and none is quoted. Facts 29 to 31 were established late, by writing tests
whose results looked wrong and going back to check.

1. Transmitter-side stage order, from the WLAN station node model's pipeline attributes:
   rxgroup, txdel,
   closure, chanmatch, NONE (tagain), propdel.
2. Receiver-side stage order, same file: NONE (ragain), power, bkgnoise, inoise, snr, ber, error,
   ecc. Both antenna-gain stages are NONE in the WLAN station.
3. Receiver-group selection, from the receiver-group configuration process model: "All
   Transmitters" or a
   per-rxgroup model; a calculation start time and a recomputation interval whose special value
   "Never" means once; a Distance Threshold and a Pathloss Threshold with "Distance and Pathloss
   Match" / "Distance or Pathloss Match"; explicit Exclude/Consider for the transmitting node's
   own receivers, shipped default Consider.
4. The WLAN default modulation is `dpsk` on both the transmitter and the receiver channel, not
   the kernel's `bpsk`.
5. PHY constants per technology, from the MAC process model: FHSS slot 50 us, SIFS 28 us,
   CWmin 15, CWmax 1023, PLCP 128 us. DSSS slot 20 us, SIFS 10 us, CWmin 31, CWmax 1023, PLCP
   long 192 us / short 96 us. IR slot 8 us, SIFS 10 us, CWmin 63, PLCP 57 us at 1 Mbit/s and
   45 us at 2 Mbit/s. OFDM-11a slot 9 us, SIFS 16 us, CWmin 15, PLCP 20 us, minimum mandatory
   6 Mbit/s. ERP-OFDM-11g slot 9 us, SIFS 10 us, CWmin 15, signal extension 6 us.
6. Statistic wiring, from the station node model: transmitter `radio transmitter.busy` to MAC
   `instat [1]`; receiver `radio receiver.received power (W)` to MAC `instat [0]`.
7. Physical carrier sense is `op_stat_local_read(channel) > threshold`, the threshold coming from
   the attribute `"Packet Reception-Power Threshold"` in dBm converted as `pow(10, dBm/10)/1000`.
   The statistic wire's `"high threshold trigger"` is set to the same value, and the SAME
   threshold is copied into the station's own receiver channel, where the ecc stage reads it.
   The trigger is NOT set here and cannot usefully be: section 4.2 says why. The receiver-side
   copy is.
   **The comparison and the conversion are implemented; the wire's high threshold is NOT** - the
   builder installs the received-power wire with default triggers (rising and falling, no
   threshold). The determinism review found this. It is not a free fix: `stat_wires_evaluate` ORs
   its triggers, so adding `high` on top of rising/falling would change nothing, and the
   reference's own behaviour (presumably rising/falling off and the threshold alone) was not
   measured. The consequence is in the cost section: every power change at every receiver in the
   group wakes that node's MAC, whether or not it is anywhere near able to decode. Open item 17.
8. Frame and PLCP sizes in bits: ACK 112, CTS 112, RTS 160, BAR 192, BA 1216, MPDU header 224,
   QoS MPDU header 240, maximum MSDU 18432, SERVICE+TAIL 22, default PLCP overhead field 57.
9. Frame-type codes, from the MAC frame-type enumeration: Beacon 0x08, Action 0x0D, BAR 0x18, BA 0x19,
   RTS 0x1B, CTS 0x1C, ACK 0x1D, Data 0x20, None 0xFF.
10. The PLCP-as-bits trick: the `PLCP_Preamble_and_Header` field is 57 bits because 57 bits at
    1 Mbit/s is the 57 us IR preamble, and the difference between the real preamble time in bits
    at the frame's rate and 57 is added as bulk size. The format's own documentation gives
    `11 * 192 - 57 = 2055` bits for a long-preamble DSSS frame at 11 Mbit/s.
11. ICI formats: `wlan_mac_request` = {dest_addr (int, -1), protocol_type (int, -1),
    type_of_service (int, 0)}; `wlan_mac_ind` = {dest_addr, src_addr, protocol_type}.
12. Load semantics: on a higher-layer arrival, `Load (packets/sec)` gets 1.0 then 0.0 and
    `Load (bits/sec)` gets the data size then 0.0. Throughput is the same shape at the receiver
    on delivery to the higher layer.
13. `Delay (sec)` is `current_time - op_pk_stamp_time_get(pk)`, measured at the receiver.
14. Backoff accounting: `backoff_slots = floor(op_dist_uniform(max_backoff + 1))`; the interrupt
    is at `current_time + backoff_slots * slot_time`; the slot count is written to
    `Wireless Lan.Backoff Slots (slots)` beside the timer and NOT inside the branch that draws a
    new value, so the statistic records every arming of the timer and a resumed backoff reports
    the slots that are left; a freeze keeps
    `ceil((intrpt_time - current_time - PRECISION_RECOVERY) / slot_time)`.
15. Media Access Delay is `current_time - receive_time_dcf`, written only when the first fragment
    (fragment number 0) begins its first transmission - once per MSDU, not per retry.
16. Retransmission Attempts is written on success as `short_retry_count + long_retry_count`.
17. Retry limits come from `"Short Retry Limit"` and `"Long Retry Limit"`; the frame is discarded
    when either counter reaches its limit.
18. Derived spaces: `difs = sifs + 2 * slot`, `pifs = sifs + slot`,
    `eifs = difs + sifs + TXTIME_CTRL_DR(ACK, minimum mandatory rate)`.
19. The 802.11b channel plan: bandwidth 22 MHz, spacing 5 MHz, 11 channels, channel 1 minimum
    frequency 2401 MHz, channel 11 maximum 2473 MHz, chip rate 11 Mcps, minimum mandatory
    1 Mbit/s, and a non-overlapping channel step of `ceil(bandwidth / spacing)` = 5. For 11a:
    20 MHz bandwidth and spacing, first channel 5170 MHz, 12 channels.
20. The 802.11g signal extension applies above 5.5 Mbit/s but NOT at 11 Mbit/s.
21. Statistic names: local under `"Wireless Lan."`, the seven globals under `"Wireless LAN."` -
    the capitalisation genuinely differs, confirmed by which registrations carry the global
    scope flag. The globals are
    Throughput (bits/sec), Delay (sec), Load (bits/sec), Media Access Delay (sec),
    Retransmission Attempts (packets), Data Dropped (Retry Threshold Exceeded) (bits/sec) and
    Data Dropped (Buffer Overflow) (bits/sec).
22. The attribute names the MAC reads, including `"Rts Threshold"` with exactly that spelling.
    The full list is in `attr::`.
23. FSM state names in the MAC process model: IDLE, DEFER, BKOFF_NEEDED, TRANSMIT, BACKOFF, FRM_END,
    WAIT_FOR_RESPONSE, BSS_INIT, SCAN, plus the `DEFERENCE_OFF` macro label.
24. The medium counts as idle when all of these hold: the receiver is not busy; a DIFS has
    passed since the receiver last went idle; a DIFS has passed since the NAV expired; and, when
    the last reception could not be decoded, an EIFS rather than a DIFS has passed since the
    receiver went idle. Each comparison carries a small precision-recovery tolerance. The NAV is
    an absolute time, not a remaining duration. The deference rule has an exemption that lets an
    ACK out even while the receiver is busy, and a transmission is treated as complete on the
    transmitter-busy statistic's interrupt.
25. The MAC frame format's fields: PLCP_Preamble_and_Header (57), Type, Wlan Header (structure, 186
    bits), QoS Control (16, unset), Frame Body (packet, inherited), FCS (32), Accept, Data Packet
    ID. 6 + 186 + 32 = 224, the measured MPDU header. The header's members are protocol_version
    2, toDS 1, fromDS 1, more_frag 1, retry 1, pwr_mgt 1, more_data 1, wep 1, order 1,
    duration 16, address_1 48, address_2 48, address_3 48, sequence_control 16, address_4 0.
26. Sequence control: sequence number 12 bits, fragment number 4 bits, mask 0x000F, wrap 4096.
27. The association bit in the capability field is 0x01. The association frame's body encoding
    was NOT established.
28. No pipeline-stage sources are present in the extracted install at all; the only radio
    header there declares a single receiver-channel state structure holding one signal-lock
    flag. So stage ORDER is verified from the attribute lists and stage BEHAVIOUR remains
    inferred. This matches netmodel's own
    `[verified order; behaviour inferred]` annotation.
29. Fragmentation, from the MAC process model: the threshold is an attribute in OCTETS which the
    model multiplies by 8 to get bits, -1 is the sentinel for "do not fragment", and the
    comparison is against the MSDU's own size and not the MAC frame's. Each fragment but the
    last carries exactly the threshold in bits, and the transmitted frame's size is that plus
    the MPDU header. The fragment count is the integer quotient of the MSDU size by the
    threshold; the remainder is what is left over; a non-zero remainder adds one more fragment,
    and a zero remainder makes the last fragment a full one. The threshold applies when the
    MAC destination is a unicast address OR the station is a non-AP member of a BSS - in which
    case even a broadcast MSDU goes to the access point as a unicast frame and so is
    fragmentable. An ad-hoc station's broadcast and an access point's own broadcast are exempt.
    Needing more than 16 fragments is a fatal error whose diagnostic points the reader at the
    large-packet-processing attribute.
30. The RTS threshold has the same octets-times-8 and -1 treatment and the same
    unicast-or-BSS-member precondition as fact 29, and what it is compared against is the MSDU's
    size plus the MPDU header - the whole MSDU's, not a fragment's.
31. The retry counters: the short counter is the one that advances when the frame that failed
    was an RTS, or was a data frame that did not require RTS protection; the long counter
    advances only for a data frame that did. So an ordinary unprotected data frame counts
    SHORT, which is the opposite of what the names suggest and of what this module did until the
    tests caught it.
32. `Accept` is a field of BOTH WLAN packet formats, and its documented purpose is the pipeline
    stage's verdict: the stage enables it when the received frame is erroneous. The MAC's own
    deference logic carries a wait-EIFS flag that it sets when a reception was bad or `Accept`
    came back false, and when it does it pushes the NAV out to
    `receiver_idle_time + EIFS - DIFS`, schedules the next contention at
    `max(receiver_idle + EIFS, NAV + DIFS)`, forces a backoff, and clears the flag - resetting
    the NAV to the current time - on the next error-free reception. Both formats also carry
    0-bit simulation-only fields (`Tx Data Rate`, default 1000000.0, and `PHY Info`), so a 0-bit
    field that moves information between modules without costing air time is the reference's own
    device, not an invention here.
33. The indication ICI `wlan_mac_ind` has exactly three attributes - `dest_addr`, `src_addr`,
    `protocol_type` - and the MAC fills `src_addr` with the ORIGINATING station's address, not
    the address of whoever transmitted the frame it just received. `protocol_type` is the number
    the sending higher layer put in its request ICI; the MAC keeps it in its own per-MSDU queue
    entry, carries it across a relay, and sets it on the indication it hands up.
34. `"Max Receive Lifetime"` is not decoration: the reference arms a timed flush of its
    reassembly buffer at twice that value and, on each arriving fragment, discards a
    defragmentation entry whose arrival time is at least that old.

## 10. Open items

1. **Radio traffic cannot cross a partition boundary.** Every radio node shares the medium's
   partition, so the determinism sweep over partition counts exercises the kernel's parallel
   machinery with non-radio load but never with radio load. Lifting it needs a lookahead bound
   for a medium whose propagation delays change with position - the same problem netmodel has.
2. **No comparison against the reference simulator.** No VM run was obtained - the shared VM's
   poller did not consume any queued request during this session, including requests already
   waiting from other agents - so no statistic of this module has been compared with the
   reference's and there is no `validation.md` section for it. Section 6.1's comparison is
   against a published analysis and, since 19 December 2026, against an independent third-party
   oracle (ns-3.46, `validation.md` section 30) - which is not the same thing as the reference and
   does not close this item. This is still the largest single gap in the module's evidence and the
   first thing the next session should attempt.
3. **Closure is planar range.** `earth_line_of_sight` is a flag nothing reads; there is no
   terrain, diffraction, multipath, fading or shadowing.
4. **Antenna gain is nearest-neighbour.** No interpolation between tabulated directions. Two
   more things about the lookup, found by the fidelity review and left as they are: the query
   direction is formed by subtracting the boresight's azimuth and elevation INDEPENDENTLY rather
   than by rotating into the antenna's frame, which is exact for a boresight elevation of zero -
   every scenario on this branch - and approximate otherwise; and the resulting elevation is not
   folded back into [-90, 90], so a steeply tilted boresight picks a mirrored table row. Both
   change measured gains, so neither was changed on a guess. The lookup is also O(n) with an
   `acos` per table point, 949 of them for `sector()`, evaluated per transmission per receiver.
5. **No PCF, no 802.11e, no 802.11n** (section 8). The measured constants and attribute names for
   PCF and for block ack exist and nothing reads them, which is a trap for a future reader who
   assumes a name in `attr::` means a behaviour.
6. **No scanning, probing or roaming**, and no SCAN state.
7. **The IP-over-WLAN end-to-end run is asserted as a contract, not executed.** The test binary
   does not link the `ip` module; `test_bss.cpp` checks that the ICI formats and model names the
   stack needs are present and correct, which is the part that can silently rot, but the packets
   are not actually pushed through `ip` here.
8. **No CLI and no model-file support.** A wireless scenario must be built in C++.
9. **The association exchange is not the reference's bytes** (fact 27).
10. **The radio and SAR KPs remain unimplemented in `process`**, so a model written against the
    `op_*` layer rather than against this module's C++ cannot drive a radio. Deliberate: the
    `process` module was left untouched so three sibling branches could be merged.
11. **Five bugs were found by these tests and fixed on this branch**, and they are worth recording
    because four of them are the same shape - a side effect in a state's enter executive that an
    unforced self-loop ran again, or a flag consumed before the condition that tested it:
    (a) TRANSMIT re-sent a frame on every interrupt during a transmission; (b) BACKOFF re-armed
    its timer; (c) WAIT_FOR_RESPONSE's exit executive consumed the ACK flag its own transition
    condition then tested, so the station never left the state; (d) a frozen backoff was re-armed
    while the medium was still busy, so its timer expired inside another station's frame, the
    transition refused it, and the station dropped out of contention entirely - 1818 transmissions
    against 24 in a two-sender scenario; (e) the access point recorded the address it should relay
    to in a vector nothing read and destroyed the frame.

    The FSM has since been audited for the rest of that shape, and the audit is closed rather
    than open. Four of the nine states are FORCED - INIT, BSS_INIT, BKOFF_NEEDED and FRM_END -
    so they are entered and left in the same invocation and cannot self-loop. Of the five
    unforced states, IDLE and WAIT_FOR_RESPONSE have no enter executive at all; DEFER's
    recomputes an absolute target from `rcv_idle_time_`, the NAV and `response_due_` and is
    therefore idempotent; and BACKOFF and TRANSMIT are the two with side effects, guarded by
    `backoff_pending_` / `backoff_frozen_` and `transmitting_`. Anything added to an unforced
    state's enter executive needs the same treatment, and anything that a transition condition
    reads must not be consumed by that state's exit executive - which is what FRM_END being the
    single place that consumes a response outcome is for.
12. **An access point has no portal** (section 8): everything it relays goes back over the air,
    so a BSS cannot be bridged to a wired segment. This is the next thing to build if the module
    is to carry a realistic enterprise topology.
13. **A collision costs the ACK timeout plus an EIFS here.** Correct per the standard, more than
    Bianchi charges, and unverified against the reference. Until the review on
    `sim/wireless-review-fidelity` this item was simply FALSE: `wait_eifs_` was set by nothing
    and the receiver destroyed every frame it could not decode, so a collision cost a DIFS. It
    is true now, and section 6.1 records what it moved.
14. **A BSS member's broadcast MSDU goes straight onto the air, so it is neither fragmented nor
    RTS-protected.** The reference sends it to the access point as a unicast frame instead, and
    therefore does fragment and protect it (facts 29 and 30). Making this module agree means
    routing a station's broadcast through its AP and having the AP re-broadcast it, which
    changes broadcast delivery, the relay statistics and every BSS throughput number on this
    branch. There are no reference figures to check the result against (open item 2), so the
    difference is recorded rather than guessed at. The two agree for an ad-hoc station and for
    an access point.
15. **The reception-power threshold is per receiver but the carrier-sense and ecc comparisons
    differ by one point.** Carrier sense uses `power > threshold`, matching the reference's own
    `>`; the ecc stage uses `power >= threshold`. A reception at exactly the threshold is
    therefore decodable but does not make the medium busy. Unreachable in practice - the
    received power is a double computed from a distance - and left as it is rather than changed
    on a guess about which comparison the reference's receiver-side copy uses.
16. **Transmitting a response throws away a pending backoff.** Entering TRANSMIT resets the
    backoff state unconditionally, so a station that freezes a backoff and then sends an ACK or
    a CTS draws a fresh one instead of resuming. The standard keeps the counter; the reference
    clears it at six specific points rather than on every transmission. Not fixed here because
    it changes the fairness and throughput of every contended scenario on this branch and there
    are no reference figures to check the result against. `backoff_arms()` against
    `drawn_backoffs().size()` is the probe.
17. **The receiver RNG's stream id can collide with a process's.** `rng` requires every
    generator to have its own `(seed, stream_id)` coordinate.
    `WirelessShared::rx_rng(radio)` uses `radio | (1 << 40)` and `process` gives each module's
    root process `((node << 32) | objid, substream 0)`, so the two are the SAME coordinate when
    `node == 256` and the module's object id equals that receiver's registry index - reachable
    in a scenario of 257 or more nodes, which a few hundred stations is. The effect is two
    correlated streams rather than a crash, and it is deterministic, so no determinism test can
    see it. The one-line fix is to tag the receiver streams with a bit no node id can reach,
    `1 << 63` instead of `1 << 40`. It is not applied here because changing a stream coordinate
    changes which frames take bit errors in every scenario on the branch, and the saturated
    throughput test has 0.004 of headroom left (section 6.1). It belongs in the same change as
    a re-measurement of that test.
    The determinism review found this independently (its own item on the same key space), so
    two reviewers reading different parts of the module arrived at the same collision.

The items below were added by the determinism, concurrency and cost review of this branch.
Its item on the RNG key space is recorded as item 17 above, which the fidelity review
found independently.

18. **The receiver group is computed once per transmitter and never recomputed.** `kRxGroupRecompute`
    is defined and handled and `recompute_groups()` exists, but nothing in the module ever
    schedules that interrupt and nothing calls that method, so the "calculation start time" and
    "recomputation interval" of fact 3 are not modelled at all: the group of a transmitter is
    whatever its geometry said at its FIRST transmission, for the whole run. With the shipped
    defaults (no distance and no pathloss threshold) the group is every receiver in the network
    and the freeze is invisible, which is why no test of the module saw it - the mobility tests'
    distance cliff comes from SNR, not from the group. The moment a scenario sets a threshold and
    a node moves it matters, in both directions, and
    `test_determinism_review.cpp` pins both: a station driving from 5 km in to 50 m behind a
    1000 m group threshold is never heard, and one driving from 50 m out to 5 km keeps being
    reached. **Both of those tests must be inverted when the recomputation interval is built.**
19. **A `WirelessShared` belongs to one network and one run,** and the handle that finds it is
    checked both ways. It holds the radio registry, the
    receiver-group cache, every receiver's reception state and every receiver's RNG stream, and
    before the review nothing stopped it being installed into a second network, where all of that
    would carry over and the second run's answer would depend on the first. `try_install` now
    refuses it and names the reason, `install` reports the refusal on the network, and `reset()`
    is the deliberate way to reuse the object. The handle `install` writes into the network's
    attributes is an index into a process-wide table, and the review also made that table reuse
    the slots destroyed instances leave behind, so a long-lived process that builds many scenarios
    does not grow it without bound - which means a handle left in an old network can now NAME a
    live instance, so `of()` additionally checks that the instance it finds agrees it belongs to
    the network asking. Without that check a network whose shared state had been destroyed
    resolved to the NEXT scenario's registry (measured: the review's test fails with the check
    removed), which is a cached value surviving a run in the worst possible way.
20. **The medium does O(N) work per transmission with no spatial pruning in the shipped defaults.**
    `PipelineDefaults` leaves the closure range, the group distance threshold and the group
    pathloss threshold all at infinity, so every transmission fans out to every receiver channel
    in the network however far away it is: a deep packet copy, a `std::map` insertion, two remote
    interrupts, two received-power samples and two statistic-wire interrupts into that node's MAC
    per (transmitter, receiver) pair. Total work is therefore quadratic in the station count at
    fixed per-station offered load. A scenario that wants a large network must set
    `PipelineDefaults::max_range_m` or a group threshold itself - and open item 14 then applies.
21. **The received-power wire's high threshold trigger is not set** (fact 7). The MAC's own
    comparison against the dBm-derived threshold is implemented and tested; the wire that wakes it
    fires on every rising and falling edge instead. This is what makes the per-pair MAC
    invocations of item 16 happen at all. Fixing it needs the reference's own trigger
    configuration measured first, because `stat_wires_evaluate` ORs its triggers and simply adding
    the threshold would change nothing.
22. **`Network::errors()` is ordered by arrival, not deterministically** (a pre-existing `process`
    property, not this module's). Errors are appended under a mutex from whichever partition
    raised them, so with more than one partition their ORDER depends on the threads. Both
    determinism tests only ever assert the list is empty, and the review's fingerprint records
    only its size, which is safe; a future test that indexes into it would be flaky under threads.
23. **Bit identity is claimed for one platform, and this is the module where that matters most.**
    `sim/docs/netmodel.md` already records that the radio path (`pow` for Friis, `log10` for SNR,
    `exp`/`log` curve interpolation, `erfc` when the textbook curves are generated) and the
    binomial sampler depend on the platform's libm. Section 5 of this document did not say so,
    and this module is where a last-bit difference has somewhere to go: `ber` feeds an integer
    error count, which feeds `accept`, which decides whether a frame is delivered and so the whole
    ACK and retry sequence after it. MEASURED (`test_determinism_review.cpp`): a `std::nextafter`
    one-ulp increase in `ber`, applied to every segment of every reception in a two-station run
    at 900 m where receptions are both accepted and rejected, changes NOTHING - the integer error
    count absorbs it, because it only moves when a uniform draw lands in a sliver of width about
    1e-16. So the amplification risk is real in principle and not observable in practice. What a
    different libm WOULD still move is the recorded value of the SNR and BER statistics
    themselves, which are doubles, so a cross-platform comparison of this module's statistics is
    not bit-for-bit. No test covers a second platform.
24. **The antenna-pattern lookup is O(table size) with a transcendental call per candidate.**
    After the review's caching it is one `cos` and one `acos` per candidate per lookup, twice per
    (transmitter, receiver) pair per frame, which still costs a measured 13x the simulation rate
    when a 949-point sector pattern is mounted on every station (section 11). The patterns this
    module can build are regular grids in azimuth and elevation, so an index would make the
    lookup O(1); a general table needs a spatial index or a cached last answer. Nobody should
    mount a dense pattern on a large scenario until that exists.
25. **`AntennaOrientation` is not validated anywhere** - not by `AntennaPattern`, which checks
    only the table's own angles, not by `StationOptions`, not by `WlanBuilder::set_antenna`. The
    review found that the azimuth fold was a `while (deg > 180) deg -= 360` loop, so a boresight
    of 1e9 degrees cost 2.8 million iterations and one of 1e300 never returned at all (measured:
    the test was killed after 25 s). It now uses `std::remainder` and reads a non-finite
    boresight as "on boresight", which is bounded and deterministic but still silent. A validating
    setter that returns `std::expected` would be better and is not there.
26. **`WlanMac::drawn_backoffs_` is a test hook in the production model and grows without
    bound.** Every backoff drawn in the whole run is appended to a `std::vector<std::uint32_t>`
    that nothing but the determinism tests reads - which is also why the review's fingerprint can
    compare the whole draw sequence, so this is useful, not merely waste. It costs about 96 KB per
    station over 8 simulated seconds of saturated traffic and is never trimmed. A long run should
    be able to turn it off, or it should be a rolling hash of the sequence rather than the
    sequence.
27. **Three smaller untidinesses the review did not change, to keep the diff a review's.**
    `WirelessShared::position_of_node` is dead code and scans every registered radio to answer;
    `RadioTransmitter::done_` is assigned and never read; and `WlanMac::c_backoff_completed` is an
    FSM *condition* that mutates state through a `const_cast`, which is deterministic (the kernel
    evaluates conditions in declaration order, once each) but makes the FSM's behaviour depend on
    whether a condition is evaluated, which the engine does not promise in general.
28. **Nothing in this tree is ever built optimised.** `sim/CMakeLists.txt` sets no
    `CMAKE_BUILD_TYPE` and adds no `-O` flag, so every ctest timing and every cost figure in this
    document and in the module's history is `-O0`, with ASan/UBSan on top by default. The review
    measured the cost on a separate `-DCMAKE_BUILD_TYPE=Release -DNETLAB_SANITIZE=OFF` build to
    get a figure that means anything; the project has no such configuration of its own.

## 11. Cost, measured

Every figure here is MEASURED by a standalone harness
(`wlcost.cpp`, kept outside the repository because it reads the wall clock and `/proc/self/statm`,
which no part of the module may do) linked against a
`-DCMAKE_BUILD_TYPE=Release -DNETLAB_SANITIZE=OFF` build of the libraries. That configuration is
not one the project has: `sim/CMakeLists.txt` sets no build type and adds no `-O` flag, so every
ctest timing in this repository is `-O0` with ASan/UBSan on top (open item 25). The machine was
shared with other agents at a load average above 40 throughout, so wall times are a floor, not a
benchmark; the event, reception, sample and memory counts are exact and load-independent.

**Node scaling at fixed per-station offered load.** An ad-hoc ring of radius 40 m, every station
sending one 8000-bit MSDU every 5 ms to its neighbour at 11 Mbit/s, 1 s of simulated time:

| stations | events | events/s | transmissions | receptions begun | MSDUs delivered | statistic samples | resident growth |
|---|---|---|---|---|---|---|---|
| 2 | 16 763 | 4.3 M | 979 | 1 958 | 359 | 22 434 | 1.1 MB |
| 4 | 38 568 | 3.8 M | 1 347 | 5 388 | 645 | 58 598 | 1.6 MB |
| 8 | 70 701 | 3.0 M | 1 366 | 10 928 | 617 | 108 281 | 2.9 MB |
| 16 | 143 122 | 2.6 M | 1 492 | 23 872 | 680 | 217 476 | 4.9 MB |
| 32 | 315 759 | 1.6 M | 1 801 | 57 632 | 832 | 443 791 | 9.9 MB |
| 64 | 731 907 | 1.9 M | 2 259 | 144 576 | 1 024 | 929 219 | 19.8 MB |

**Receptions begun is exactly `stations x transmissions` at every size**, and events per
transmission goes 17, 29, 52, 96, 175, 324 - about `5N`. That is the shape of open item 16: with
the shipped defaults nothing is pruned by distance, so every frame costs four events per other
station (two reception boundaries and two statistic-wire interrupts into that station's MAC),
one deep packet copy and one `std::map` insertion, however far away that station is. Total work
is linear in the station count per frame, i.e. quadratic in the station count at fixed
per-station load; here the medium saturates before that shows in the total, which is why the
transmission count barely moves.

**The cost is paid whether or not anybody can decode.** The same ring spread over 4 km: at 8
stations, 1 257 transmissions produce 10 056 receptions, 55 181 events and **zero** delivered
MSDUs - no station is within range of the one it addresses, and the full fanout is paid anyway. At
32 stations over 4 km: 4 869 transmissions, 155 808 receptions, 698 800 events, 1 694 MSDUs.

**Doubling the offered load.** Eight stations, interarrival from 20 ms down to 1.25 ms:
transmissions stay flat at 1 108, 1 375, 1 366, 1 365, 1 365 and delivered MSDUs at 360, 621, 617,
630, 630, while events grow only from 51 711 to 83 795. The medium saturates and the surplus
becomes queue depth rather than work, which is the right behaviour - but see the next paragraph
for where the surplus goes.

**Two things grow without bound with the length of the run.** With `Buffer Size` at its shipped
default of 0, which this module documents as "unlimited", an overloaded station's higher-layer
queue grows for ever. MEASURED, eight stations at a 0.2 ms interarrival (about sixty times the
carried rate), resident growth against simulated time: 10.6 MB at 1 s, 35.4 MB at 2 s, 56.3 MB at
4 s, 117.1 MB at 8 s - about 15 MB per simulated second, linear, with no asymptote. Part of that
is the statistics: `op_stat_write` appends every sample to an in-memory vector and the module
writes an impulse PAIR for most of them, so the 8 s run holds 2 471 259 samples. Both are design
choices of the layers below, not bugs, but a long or overloaded wireless run needs a finite
`Buffer Size` and a results sink. `WlanMac::drawn_backoffs_`, a `std::vector<double>` that exists
only for the tests to read, also grows one entry per backoff draw for the whole run (about 96 KB
per station in the 8 s run); it belongs behind a build flag or a bounded ring.

**Memory per node.** At 64 stations the run grew resident by 19.8 MB, i.e. about 310 KB per
station per simulated second, of which 929 219 statistic samples at 16 bytes account for 14.9 MB.
Static per-node cost is small: two `RadioRegistration`s, one `RxState` and one `rng::Rng`. There is
no per-pair state: `RxState::active` and `RxState::inbox` hold only receptions in flight, which is
bounded by the number of concurrent transmissions and not by the station count squared.

**The antenna-pattern lookup is the module's one real hot spot, and mounting a pattern used to
cost a factor of twenty-four.** `AntennaPattern::gain_db` is a linear scan over the whole table
picking the nearest tabulated direction, and `AntennaPattern::sector` builds 13 elevations x 73
azimuths = 949 points. The `tagain` and `ragain` stages run it twice per (transmitter, receiver)
pair per frame. MEASURED, the 8-station ring for 1 s: 3.1 M events/s with no pattern mounted
against 128 k events/s with the sector pattern on every station - **24x**; at 16 stations,
1.6 M against 108 k. The scan recomputed the degree-to-radian conversion, `sin` and `cos` of each
TABLE entry on every candidate of every lookup, which is five transcendental calls per candidate
for values that are constants of the table. Caching the three of them per point when the table is
built leaves one `cos` and one `acos`: **2.0x faster** (128 k -> 258 k events/s at 8 stations,
108 k -> 225 k at 16), and bit-identical - the 8- and 16-station runs execute 71 910 and 178 318
events before and after, and `gain_db` evaluates the same expression on the same doubles in the
same order, with `acos` deliberately kept so that which point wins a near-tie is unchanged. The
remaining 13x against isotropic is the 949 `acos` calls per lookup; removing those needs an index
over the direction grid, which is open item 20.

**One allocation removed.** `RadioMedium::start_transmission` copied the cached receiver group
into a local vector on every transmission - one allocation of O(number of receiver channels in the
network) per frame. It now takes a reference, which is safe because the group lives in a
`std::map` node and nothing in the fan-out loop touches `groups_`. Behaviour is unchanged to the
event: the 64-station run executes 731 907 events before and after. The wall-clock effect is below
the noise of this machine, so no speedup is claimed.

**Suite cost.** See the table in section 6 for the measured wall times and memory under all
three configurations. The target carried no `TIMEOUT`, so it ran against ctest's 1500 s default;
the suite has been measured at 681 s under TSAN on a machine carrying three sibling agents'
builds, a margin of 2.2x, and the review set `TIMEOUT 2400` - which is what `validate` already
does for its own long cases - so a loaded machine reports a slow suite rather than a failing one.
