# Case specification: `wlan-dcf-two-station`

**This file is a specification, not case notes.** No `ValidationCase` for `wireless` exists, there is
no runner, no reference file of any kind, and `sim/docs/validation.md` contains not one occurrence of
the words wireless, WLAN or radio. What follows is what the case will be, written before any
reference data exists.

Status: **specified, not yet measured.** `state = CaseState::Pending`.

**Clean room.** What is said below about the reference simulator is a statement about statistic
names, attribute names, pipeline-stage program names, node-model contents, process-model counts and
file kinds - facts - read off the read-only installation at `/home/user/opnet_std/std/`. No source
text, comment or documentation prose of that installation appears here or anywhere under `sim/`.

---

## 1. The structural gap, and it is not the one a reader would guess

The reference's `wireless_lan/` tree holds **four** process models - a dispatcher, the base MAC, an
802.11e MAC and a MAC interface - plus four more in its `wireless/` tree for mobility and receiver
groups. This module implements **five**: the base MAC, the MAC interface, and three radio models of
its own (transmitter, receiver, medium) which have **no counterpart at all**, because on the
reference side the kernel does that work. There is no dispatcher on our side because we do not
dispatch between a base MAC and an 802.11e MAC.

So the process-model count is not the gap. **The gap is the radio pipeline, and it is both deeper
and more specific than the module document records.**

The transceiver pipeline has fourteen stages. The reference's WLAN station node model assigns
twelve of them and leaves two empty, and our `RadioPipeline::standard` matches that order exactly -
which `sim/docs/wireless.md` facts 1 and 2 already record. What it does **not** record, and what a
case has to be built around, is which *programs* are assigned:

| # | stage | the install's WLAN station assigns | ours |
|---|---|---|---|
| 0 | rxgroup | `wlan_rxgroup` - **WLAN override** | our own |
| 1 | txdel | `wlan_txdel` - **WLAN override** | the generic radio transmission delay |
| 2 | closure | `dra_closure` - generic | the generic one, planar range only |
| 3 | chanmatch | `wlan_chanmatch` - **WLAN override** | the generic one, wrapped so a same-node receiver is forced to noise |
| 4 | tagain | **empty** | **our antenna-gain stage - we fill a slot the reference leaves empty** |
| 5 | propdel | `wlan_propdel` - **WLAN override** | the generic propagation delay |
| 6 | ragain | **empty** | **our antenna-gain stage - the same** |
| 7 | power | `wlan_power` - **WLAN override** | the generic Friis calculation |
| 8 | bkgnoise | `dra_bkgnoise` - generic | the generic thermal calculation - **matches** |
| 9 | inoise | `wlan_inoise` - **WLAN override** | a delegation to a generic stage that **does nothing** |
| 10 | snr | `dra_snr` - generic | the generic one - **matches** |
| 11 | ber | `wlan_ber` - **WLAN override** | the generic modulation-curve lookup |
| 12 | error | `wlan_error` - **WLAN override** | the generic binomial draw |
| 13 | ecc | `wlan_ecc` - **WLAN override** | our own, a per-receiver reception-power threshold |

That assignment is identical in every WLAN-family node model in the installation - nine in the WLAN
tree plus the mobile-ad-hoc, mobile-IP, WiMAX, TDMA and application-discovery variants - and the
generic set is exactly fourteen names, matching our fourteen.

**Nine of the twelve assigned stages are WLAN-specific overrides, and there are no pipeline-stage
sources anywhere on this machine.** A search of the whole filesystem for the stage-source extension
returns nothing; the extracted library holds node models, external C, process models, packet
formats, headers and interface definitions, and no stage sources. `sim/docs/wireless.md` fact 28
records exactly that. So **the behaviour of nine of the fourteen stages is unobtainable**, and only
three - closure, background noise and signal-to-noise ratio - are stages where both sides demonstrably
use the same generic program and the arithmetic can be argued identical by construction.

This is the single most important fact in this specification. **A 1:1 comparison of a radio case's
physics is impossible today, and will stay impossible until those nine stage behaviours are
measured from outside - by running scenarios and inverting the results, which is a research project
and not a case.**

(Two smaller corrections while the pipeline is in view. `sim/docs/wireless.md` section 1 says ten of
the fourteen stages are the netmodel's and four are this module's own; its own section 2 table lists
five as this module's; the code has seven `wireless::stages::*` entries, two of which - closure and
interference noise - are pure delegations. The net truth is seven netmodel calls direct, two
delegated and five genuinely our own. And this module's own statistic
`radio receiver.signal/noise ratio (dB)` is **not attested anywhere in the installation** - see
section 4.)

## 2. What the case is, and the one principle it is built on

Two wireless stations, ten metres apart, same altitude, no access point, no mobility, no antenna
pattern. One sends a constant stream of 1000-bit payloads to the other at 11 Mbit/s DSSS; the other
receives them. The transmit power is far above the receiver's reception-power threshold and there is
no other transmitter in the network.

**The principle: every stage whose behaviour is unknown must be made non-decisive.** A stage is
non-decisive when, over the whole range of plausible behaviours it could have, the compared numbers
do not move. The operating point above is chosen stage by stage to achieve that:

| stage | why it cannot decide anything here |
|---|---|
| 0 rxgroup | two stations, both permanently in range of each other, both on the same channel. Any correct receiver-group calculation yields the one group. (Open item 18 - the group is computed once per transmitter and never recomputed - needs mobility to bite, and there is none) |
| 2 closure | ten metres, equal altitudes. Planar range and any line-of-sight refinement agree to far below any threshold. The `earth_line_of_sight` flag that nothing reads (open item 3) is therefore inert |
| 3 chanmatch | one channel, one band, no overlap question. The same-node wrap is exercised and must produce "noise", which is the only outcome either side can produce |
| 4, 6 tagain/ragain | **no antenna mount is configured**, so our two stages reduce to 0 dB with no pattern and are the identity - which makes them equal to the reference's empty slots exactly. This is the one deviation of ours that the operating point *neutralises* rather than avoids, and it is why "no antenna" is a declared parameter and not an omission. (Open items 4, 24 and 25 - nearest-neighbour lookup, its cost, unvalidated orientation - are all out of reach with no pattern) |
| 7 power, 8 bkgnoise, 10 snr, 11 ber | at ten metres with the power well above threshold, the signal-to-noise ratio is enormous and the bit error rate is numerically zero whatever curve either side uses. What the four stages have to agree on is a **binary outcome** - the frame is received - and not a number |
| 9 inoise | one transmitter, so there is no interference to accumulate and a no-op is the correct behaviour |
| 12 error | with a bit error rate of zero the binomial draw returns zero errors with probability one. **This is also what keeps the one unmatched random stream out of the comparison** (section 8) |
| 13 ecc | received power far above threshold, so the frame is accepted. The `>` versus `>=` difference between carrier sense and this stage (open item 15) needs a signal exactly at the threshold, which this one is not |
| 1 txdel, 5 propdel | **these two are NOT made non-decisive, and cannot be.** They set the transmission and propagation delay, which every delay this case compares contains. See below |

So eleven of the thirteen assigned-or-filled stages are neutralised and **two are not**. That is the
case's honest position, and section 5 turns it into the case's most useful property rather than its
weakness.

### The two stages that still decide, and why that is the point

`wlan_txdel` and `wlan_propdel` are WLAN overrides of the generic transmission-delay and
propagation-delay stages, and we substitute the generic ones. At ten metres the propagation delay is
about 33 ns and any plausible override computes the same thing from the same distance, so the
residual risk there is small. The **transmission delay is not small**: a WLAN override of it is
exactly where a physical-layer preamble and header sent at a different rate from the payload would
be accounted for, and our generic stage divides the whole frame by one rate.

That means the two delay comparisons of section 4 are not a test of our MAC; they are a **measurement
of how much the WLAN transmission-delay override differs from the generic stage**, read off a
difference. A disagreement there is a finding with a number on it, and it is the single most
valuable thing this case could produce - it would bound the one unknown stage that matters to a
real result. The case is designed so that a failure of those two targets does not invalidate the
other eleven: the packet and bit counts, the retransmission count and the drop counts are all
independent of the delay arithmetic.

## 3. The topology and configuration, parameter by parameter

| parameter | our side | reference side | why |
|---|---|---|---|
| stations | 2, `a` and `b`, built through `WlanBuilder::add_station` | 2 `wlan_station_adv` nodes | the station model carries the MAC as a queue running the dispatcher, a MAC interface processor, a transmitter channel, a receiver channel, a statistic wire, a source and a sink - which is almost exactly our `StationNode`'s shape. **There is no separate access-point node model**: a station becomes an access point by an attribute |
| access point | **none** - `access_point` false on both | `Access Point Functionality` left off | an independent basic service set. No association exchange, no beacon, no portal. Section 11 says what that costs, and it is a lot - but the association exchange is **not the reference's bytes** on our side (open item 9) and an access point here **has no portal** (open item 12), so a case built around one would be comparing a mechanism we know differs |
| positions | `(0, 0, 0)` and `(10, 0, 0)` metres | `x position`, `y position`, `altitude`, same altitudes | ten metres: close enough that the link is unconditionally good, far enough that the propagation delay is non-zero and the delay statistic can show whether propagation is in it at all - the same argument `eth-coax-bus-csmacd` makes for its 250 ns tap spacing |
| mobility | none | `Mobility Modeling Status` left disabled, no random-mobility configuration node placed | **mobility is a random source on the reference side** - its random-waypoint model draws - and a pure function of simulated time on ours. Leaving it out removes an unmatched generator and keeps open item 18 out of reach |
| antenna | **no mount** | the channels' default antenna | section 2: this is what makes our two extra stages the identity |
| physical layer | DSSS, 11 Mbit/s | `Physical Characteristics` DSSS, `Data Rate` 11 Mbit/s, channel settings left at the defaults | the 802.11b channel plan, the 20 us slot, the 10 us short interframe space and a minimum contention window of 31 are the constants the closed forms of section 5 are built on. They are this module's own constants and the case must declare them rather than inherit them |
| transmit power / threshold | power well above `rx_power_threshold_dbm`, with the margin declared as a parameter | `Transmit Power` and `Packet Reception-Power Threshold` | section 2. The margin is a declared number so that a reader can check it is not marginal |
| RTS threshold | above the frame size, so **RTS/CTS never fires** | `Rts Threshold` above the frame size | RTS/CTS is implemented on our side, to the picosecond on the clear-to-send reservation, and it is switched off here because with one sender there is nothing to protect against and it would add two frames per data frame to every count for no gain. A hidden-terminal case is where it belongs |
| fragmentation threshold | above the frame size, so **no fragmentation** | `Fragmentation Threshold` above the frame size | the same reasoning. Fragmentation and reassembly are implemented, with per-source reassembly and a receive-lifetime staleness check, and a three-station case is where they should be compared |
| retry limits | the reference's defaults, declared | `Short Retry Limit`, `Long Retry Limit` | nothing is retried here (section 4, #7), so these are pinned only so neither side runs an unstated default |
| buffer | large enough that nothing overflows | `Buffer Size` | #9 and #10 of section 4 are zero-valued controls and this is what makes them so |
| traffic | `a` -> `b`, 1000-bit payload every 10 ms, constant both, from the builder's own source | the station's `source` module with `Destination Address` set to `b`, constant interarrival and size | 100 packets/s = 100 kbit/s, which is 0.9 % of an 11 Mbit/s channel. The medium is free whenever a frame is submitted, so nothing waits for anyone else and the only wait is the DCF's own |
| `b`'s traffic | pushed out of the run, present and idle | `Start Time` effectively never | the `ptp-link-throughput-delay` discipline: the reverse direction is left present and idle rather than absent, so "nothing came back" is a measurement |
| addresses | fixed, not auto-assigned | `Address` set, not `Auto Assigned` | `Auto Assigned` draws on the reference side, and so does a `Random` destination address. Both are removed |
| window | `warmup_s` 10.005, `duration_s` 100.005 | `-duration 100.005` | 90 s = 9 000 frames, which is the sample size every band in section 5 is computed from. The 5 ms offset keeps both edges off the source's write instants, which is `sim/docs/validation.md` section 8 step 4 |
| `partitions` / `threads` | **1** / 4 | n/a | not a choice: `WlanBuilder` forces every radio node onto the medium's partition, so the model occupies exactly one however many are asked for. The runner **must** report `RunOutcome::partitions` as 1 - the gate that can print coverage it did not run is the one `sim/docs/validation.md` section 7 was rewritten for, and the bus case is the precedent. The determinism gate will report the four thread configurations and say that partition coverage is not available for this case |
| seeds | **20, sampled** | the same 20 | the backoff is drawn on both sides from streams that cannot be made to correspond, so three of the thirteen compared numbers are distributions. Twenty is sized in section 5. **Not** an arithmetic ladder: the reference's first draw is affine in the seed |

## 4. The statistics compared, by registered name and dimension

This module registers thirty-six statistic names. **All thirty-two WLAN names are attested verbatim**
in the installation's base MAC process model, one occurrence each - and in no other file of the
install: not in a node model, not in a header, not in external C. Thirty-one of the thirty-two are
also in its 802.11e MAC, the exception being `Wireless Lan.Backoff Slots (slots)`, which that model
replaces with a per-access-category series.

The capitalisation is not a typo and is worth stating because it looks like one: **`Wireless Lan.`
is the local family (25 names) and `Wireless LAN.` is the global family (7 names)**, and both forms
are attested in the reference's own model. No name is registered in both scopes.

Our nineteen attribute names are all attested verbatim in both of the reference's MAC models.

One name is missing on our side: **the reference's base MAC also registers a global
`Wireless LAN.Network Load (bits/sec)`**, through a dimensioned or global helper, four occurrences
across its two MAC models. For a base-DCF case that is the **only** base-MAC statistic we lack, and
closing it is a one-line change worth making before this case is written even though the case does
not compare it (one sender means the network load is the station's load, so it would be a second
copy of #1).

**The composition of a reference-side pattern for this module is not the usual five-part form.** The
station node model promotes its MAC statistics under the **module instance** name, so the composed
hierarchical path is `<node>.wireless_lan_mac.Wireless Lan.<statistic>` - the module token is the
*instance* name and not the process-model name. Getting that wrong is the one mistake that makes a
capture come back empty, and it has cost this project a whole capture twice. **Export the
`-vector_header` summary of one run and read the names out of it before writing a single pattern**:
the procedure `ptp-link-throughput-delay` established and `mm1-queue` followed.

### Compared: exact

| # | our key | reference pattern | dimension | closed form |
|---|---|---|---|---|
| 1 | `a.mac \| Wireless Lan.Load (bits/sec) \| sum-per-time` | `...a.wireless_lan_mac.Wireless Lan.Load (bits/sec)` | bits/s | 100 000 |
| 2 | `a.mac \| Wireless Lan.Load (packets/sec) \| sum-per-time` | `...(packets/sec)` | packets/s | 100 |
| 3 | `b.mac \| Wireless Lan.Throughput (bits/sec) \| sum-per-time` | `...b.wireless_lan_mac.Wireless Lan.Throughput (bits/sec)` | bits/s | 100 000 |
| 4 | `a.mac \| Wireless Lan.Data Traffic Sent (packets/sec) \| sum-per-time` | `...` | packets/s | 100 |
| 5 | `b.mac \| Wireless Lan.Data Traffic Rcvd (packets/sec) \| sum-per-time` | `...` | packets/s | 100 |
| 6 | `a.mac \| Wireless Lan.Control Traffic Rcvd (packets/sec) \| sum-per-time` | `...` | packets/s | 100 |
| 7 | `a.mac \| Wireless Lan.Retransmission Attempts (packets) \| mean` | `...` | packets | 0 |
| 8 | `a.mac \| Wireless Lan.Queue Size (packets) \| time-average` | `...` | packets | 0 |
| 9 | `a.mac \| Wireless Lan.Data Dropped (Retry Threshold Exceeded) (packets/sec) \| sum-per-time` | `...` | packets/s | 0 |
| 10 | `a.mac \| Wireless Lan.Data Dropped (Buffer Overflow) (packets/sec) \| sum-per-time` | `...` | packets/s | 0 |

#5 against #4 is the losslessness statement across the air. #6 is the acknowledgement stream seen
from the sender: one ACK per data frame, which is the only control traffic in this scenario, and it
is the number that says the handshake completed every time rather than being inferred from #5.

#7 to #10 are zero-valued controls and they are what establish that the radio link really is
unconditionally good: one transmission attempt per frame means nothing was ever lost to the channel,
so the four stages of section 2 that have to agree on a binary outcome did agree, on all 9 000
frames, on both sides. **That is the strongest statement this case can make about the radio
pipeline**, and it is a statement about agreement on an outcome rather than on arithmetic - which is
exactly as much as nine unknown stage bodies permit.

### Compared: distributional

| # | our key | dimension | closed form | the distribution |
|---|---|---|---|---|
| 11 | `a.mac \| Wireless Lan.Backoff Slots (slots) \| mean` | slots | 15.5 | `floor(uniform(CWmin + 1))` over {0..31}, mean 15.5, sd `sqrt(1023/12)` = 9.230 |
| 12 | `a.mac \| Wireless Lan.Media Access Delay (sec) \| mean` | sec | DIFS + 15.5 slots = 50 us + 310 us = **360 us** | the same draw scaled by the 20 us slot, sd 184.6 us |
| 13 | `(global) \| Wireless LAN.Delay (sec) \| mean` | sec | #12 plus the transmission and propagation delay | the same draw plus two deterministic terms |

#11 is the case's one **three-way** comparison, and it is why the backoff is worth comparing at all:
the closed form `15.5` comes from the standard's own contention window and from nothing either
simulator chose, so a one-sample test against theory sits beside the two-sample test against the
reference. `mm1-queue` is the precedent and it is the strongest shape a stochastic comparison can
take - two simulators agreeing with each other *and* with a formula neither was fitted to.

#13 is the delay that contains the transmission-delay stage, and section 2 explains why a
disagreement there is a finding rather than a defect of the case. It is the **global** family, hence
the `LAN` spelling and the `(global)` owner.

### Declared and not compared

| name(s) | why not |
|---|---|
| **`radio receiver.signal/noise ratio (dB)`** | **not attested anywhere in the installation.** Zero occurrences. The only signal-to-noise string there is channel-scoped and in a jammer node model, spelled with the receiver instance and a channel index in front of it. **Our name is a house name**, and since the harness compares by name, a target carrying it could never match. This specification records it as a naming defect to be fixed - our registered name should be the installation's composition - and excludes it meanwhile |
| `radio receiver.busy` | attested **once**, in a jammer node model, and **in no WLAN node model at all**. Whether a WLAN scenario can select it as a probe is unverified; plan for it not to be |
| `radio transmitter.busy`, `radio receiver.received power (W)` | both attested in 21 and 19 WLAN-family node models respectively, as statistic-wire source names. **Not compared, and deliberately recorded as a capture-only observation instead.** The received power is a direct reading of the `wlan_power` override - the single most informative number about the unknown half of the pipeline - but there is no prior from which to derive a band, and a band chosen after seeing the measurement is not a band (`sim/docs/validation.md` section 8 step 5). So the capture records both sides' values side by side in this file, with no verdict, as **the measurement that bounds how far the WLAN power override departs from the generic Friis calculation**. That is the `ptp-link-throughput-delay` treatment of its silent reverse direction, applied to a number that is loud |
| `Wireless Lan.AP Connectivity` | no access point in this scenario |
| `Wireless Lan.Management Traffic Sent` / `Rcvd` (4 names) | no beacons, no association: an independent basic service set sends no management frames here. Both sides silent; evidence, not a comparison |
| `Wireless Lan.Delay (sec)`, `Media Access Delay (sec)`, `Retransmission Attempts (packets)`, `Throughput (bits/sec)`, `Load (bits/sec)` and the two `Data Dropped` names in their **global** (`Wireless LAN.`) spellings | the same quantities as the local ones with one station contributing. #13 is the one global target kept, as the check that the global family is registered and written at all |
| `Wireless LAN.Network Load (bits/sec)` | **not registered on our side** (above). With one sender it would duplicate #1 |
| the reference's 802.11e names - `Wireless Lan.Management Traffic Dropped` x2, `WLAN Block-ACK.Total Reordering Buffer Size (bytes)`, and the twelve-name per-access-category group | **802.11e does not exist on our side**: the quality-of-service control field is declared and never set, the block-acknowledgement sizes and codes are present and never sent (open item 5). Thirteen names with no counterpart, listed so the absence is on record |
| everything about mobility, roaming, scanning, probing and the point coordination function | none implemented (open items 5, 6) |

## 5. The bands, and where each number comes from

* **#1 to #6, the exact rates**: `EquivalenceBand{.absolute = 1e-9, .relative = 1e-12}`, the suite's
  standing band for a rate that is an exact integer count divided by an exact window length. 9 000
  frames over 90 s is 100 frames/s exactly and 9e6 bits over 90 s is 100 000 bit/s exactly; both are
  exact in binary, which is the same property `ptp-link-throughput-delay` relies on.
* **#7, the transmission attempts**: `EquivalenceBand{.absolute = 1e-12}`. The value is exactly 1
  per frame on both sides or the channel was not clean; the band is numerical noise. The same band
  `eth-coax-bus-csmacd` uses for the same assertion.
* **#8 to #10, the zero-valued controls**: `EquivalenceBand{.absolute = 1e-9}`. A purely relative
  band collapses to nothing against a reference of zero and is reported as inconclusive with the
  advice to add a floor; this is that floor. Any non-zero value fails.
* **#11, the mean backoff**: `EquivalenceBand{.absolute = 0.15}` slots, and the derivation is the
  power calculation, done before the capture as section 8 step 5 requires. The per-sample standard
  deviation of `floor(uniform(32))` is `sqrt((32^2 - 1)/12)` = 9.230 slots. Over 9 000 draws a
  run's mean has a standard error of `9.230 / sqrt(9000)` = 0.0973 slots; over 20 runs the mean of
  means has 0.0218, and the standard error of the **difference** of the two sides' means is
  `sqrt(2) x 0.0218` = 0.0308 slots. Four of those is 0.123, and the band is **0.15 slots** - the
  `mm1-queue` convention of four standard errors, rounded up. **What it can decide:** the
  equivalence test concludes only while the observed difference stays below
  `0.15 - t(0.95, 38) x 0.0308` = **0.098 slots**, which is 0.63 % of 15.5 - where `t` is the
  **one-sided** 1.686 of the equivalence test and not the two-sided 2.024, which is the convention
  `rip-convergence`'s own decidability table uses. That number is written
  down now so that a reading beyond it is answered with more seeds and not with a wider band.
* **#12, the mean media-access delay**: `EquivalenceBand{.absolute = 2.5e-6}` s, by the same
  calculation scaled by the 20 us slot. The per-sample standard deviation is
  `9.230 x 20 us` = 184.6 us; over 9 000 samples a run's mean has 1.946 us; over 20 runs, 0.435 us;
  the difference of the two means, 0.615 us; four of those, 2.46 us, rounded to **2.5 us**, which is
  0.69 % of the 360 us closed form. Decidable while the difference stays below
  `2.5 - 1.686 x 0.615` = **1.46 us**.
* **#13, the mean end-to-end delay**: the same **2.5e-6 s**, and this is a deliberate choice that
  has to be defended. The statistic is #12 plus two deterministic terms, so its *spread* is #12's
  spread and the same power calculation applies. But its *mean* contains the transmission-delay
  stage, which section 2 identifies as the one unknown that is not neutralised - and a frame's
  transmission time at 11 Mbit/s is about 100 us, so a WLAN override that sent a physical-layer
  preamble at 1 Mbit/s instead would add nearly 200 us, eighty bands away. **The band is kept tight
  on purpose.** A tight band on a quantity with a known unknown in it is not a mistake; it is how a
  case turns an unknown into a measured number rather than hiding it inside a tolerance. If #13
  fails while #12 passes, the difference **is** the transmission-delay override, and the case has
  measured it.

  For the record, so the alternative derivation is also on file: had #13 been a deterministic
  quantity, its band would have been `2 * ulp(100.005)` = 2.9e-14 s by the argument every other
  case's delay band uses. It is not deterministic here, so the statistical band governs - and it is
  eight orders wider, which is a fair statement of what a drawn backoff costs a delay comparison.

## 6. What makes this case inconclusive rather than failing

* **Fewer than two replications on either side.**
* **#11 or #12 inside the band but above the decidable limit** - 0.098 slots and 1.46 us
  respectively. The ordinary cost of too few replications; the answer is more seeds.
* **Any non-zero `Retransmission Attempts` above 1, or any non-zero drop count.** The channel was
  not clean on one side, so the eleven neutralised stages of section 2 did *not* all agree on the
  binary outcome, and nothing else in the list is a comparison until that is understood. The right
  report names the count. This is also the most likely way for the case's whole premise to turn out
  wrong, and it is worth saying what it would mean: that one of the nine unknown stages does
  something at ten metres that the generic one does not.
* **A non-zero queue-size time-average.** Something waited; the operating point is not the one
  specified.
* **An export whose names do not compose as section 4 predicts.** The module-instance composition is
  stated from reading a node model, not from an export, and it must be confirmed by a summary export
  before any pattern is trusted.
* **Any sign that the reference's backoff stream is not per-module as ours is.** Our backoff is drawn
  from the MAC process's own stream keyed by node and object id; the reference's MAC draws from a
  uniform distribution with the kernel's per-object stream plumbing around it, but **whether that
  stream is per-module has not been established**. If it is not, #11 and #12 compare two differently
  structured sampling processes and their verdicts are nominal in the way `ospf-convergence`'s
  traffic p-values are.

What would make it **fail**: a packet or bit rate differing, an acknowledgement missing, or #11
differing by more than 0.15 slots with the difference test resolving it - any of which is a
statement about the distributed coordination function. And #13 differing while #12 agrees, which is
a statement about the transmission-delay stage and the most useful failure this case can produce.

## 7. Why this case cannot be written today, and what it needs

Unlike `atm` and `framerelay`, nothing here is blocked by a model gap - the distributed coordination
function is implemented with nine states and twenty transitions under the reference's own state
names, RTS/CTS to the picosecond, fragmentation with per-source reassembly, binary exponential
backoff with freeze and resume, the 802.11b and 802.11a channel plans, the physical-layer rate
constants, and a real medium that posts two propagated interrupts per transmission so that carrier
sense rises strictly later at the farther station (measured: 1 000 692 ps at 300 m, 10 006 923 ps at
3 000 m).

What is missing is the harness connection and two small repairs:

1. `netlab_wireless` on `netlab_validate`'s link line.
2. `case_wlan_dcf.{cpp,hpp}` with a runner in `builtin_runners()`, built on `WlanBuilder` -
   construct the network, build, run, check errors, write results - with two constraints the runner
   must honour: **the shared wireless state must outlive the network**, and `RunOutcome::partitions`
   must report 1.
3. The case in `cases.cpp` and `--require-pass` raised by thirteen.
4. The two naming repairs of section 4: register the missing global `Wireless LAN.Network Load
   (bits/sec)`, and rename `radio receiver.signal/noise ratio (dB)` to the installation's
   composition.

And, outside this repository, an EMA generator `nlwlan.em.c`. The install has **no `.nt.m` network
model anywhere** - its example-networks directory holds one node model and a directory of
parallel-simulation models - so there is no reference WLAN scenario to copy and one must be authored
in the VM.

Two further things the generator will need that no other case's has. A wireless scenario normally
places a **receiver-group configuration** utility node, whose attributes are enumerable from the
install (affected transmitter set, initial receiver set, selection criteria, distance and path-loss
thresholds, channel match criteria, begin and end times, refresh interval, whether to exclude the
transmitting node's own receivers, the group name and the propagation model); whether a two-station
scenario needs one at all is the first thing to establish, because its defaults decide what stage 0
computes. And per node the generator must set the position attributes and the channel attributes -
data rate, bandwidth, minimum frequency, spreading code, power, modulation - as well as the
compound WLAN parameter tree; the default modulation on both channels of the station model is a
differential phase-shift keying curve, which is also our own default, and that coincidence should
be checked rather than assumed.

The simulation attributes a WLAN scenario needs are **not discoverable from this extract** - there
are no project or scenario files in it - which makes this the only case in this specification set
whose reference-side simulation attributes have to be found by experiment rather than by reading.

## 8. Randomness

**Ours: three sources, of which this operating point reaches one.**

* the **backoff**, a uniform draw from the MAC process's own stream keyed by node and object id. This
  is the one that matters, and it is drawn even with a single sender, because the coordination
  function takes a backoff after a successful transmission as well as before a contended one. It is
  what makes #11, #12 and #13 distributions;
* the **bit errors**, a binomial count drawn in the error stage from a generator keyed by the radio.
  **Unreached here**: the bit error rate is zero, so the count is zero with probability one. That is
  fortunate, because open item 17 records that this generator's stream coordinate can **collide with
  a process's** when the node identifier is 256 - the two keying schemes meet there - and a case
  that depended on error draws would have to prove it was clear of that;
* the **traffic**, which is constant here.

Propagation draws nothing: the power, thermal noise, signal-to-noise ratio and propagation delay are
deterministic functions of position, and mobility is a pure function of simulated time - and there is
no mobility here anyway.

**Theirs: the backoff is drawn from a uniform distribution in its base MAC, with the kernel's
per-object stream plumbing around it. Its random-waypoint mobility model draws, which is why
mobility is excluded. And `wlan_error`'s draw is unknown, because its source is absent** - which is
the one remaining unmatched stream question, and which this operating point removes from the
comparison by making the error count zero.

**So a 1:1 radio case has two unmatched stream questions and this case answers them by avoidance:**
the error stage's draw never fires, and the backoff's stream structure is declared as a thing the
first capture must check (section 6) rather than assumed.

## 9. What the case does not test

Almost everything, and the list is long on purpose - it is the measure of how narrow a slice of an
802.11 model is comparable today.

* **The radio physics.** Nine of fourteen stage behaviours are unobtainable and eleven of thirteen
  stages are deliberately made non-decisive (sections 1 and 2). This case does not validate
  propagation, received power, noise, signal-to-noise ratio, bit error rate or error allocation; it
  establishes that both sides agree the frame arrived.
* **Collisions.** One sender. And when a collision *does* happen, open item 13 records that our side
  charges an acknowledgement timeout plus an extended interframe space - **more than the standard
  analysis charges - and that this is unverified against the reference.** A two-sender case would
  walk straight into it, which is the next case to write and the reason this one is not it.
* **The hidden terminal**, RTS/CTS as a mechanism, and fragmentation - all implemented, all switched
  off here.
* **Association, beacons and the access point.** No access point: our association exchange is **not
  the reference's bytes** (open item 9) and our access point **has no portal**, so everything it
  relays goes back over the air and a basic service set cannot be bridged to a wired segment (open
  item 12). A case that associated would be comparing a known difference.
* **Roaming, scanning and probing** - not implemented at all (open item 6), with the roaming
  capability attribute present and unread.
* **802.11e and the point coordination function** - not implemented (open item 5), thirteen
  reference statistic names with no counterpart.
* **Mobility**, excluded because the reference's is random and ours is not.
* **Multiple basic service sets, broadcast MSDUs** - open item 14 records that a member's broadcast
  goes straight onto the air on our side, so it is neither fragmented nor RTS-protected, where the
  reference unicasts it to the access point and therefore does both.
* **A backoff interrupted by a transmitted response**, which open item 16 records as thrown away on
  our side, and **a frozen backoff's re-arm**, which open item 14's neighbours cover. Both need
  contention.
* **IP over WLAN.** Open item 7 records that the end-to-end run is asserted as an interface contract
  and **not executed**, because the test binary does not link the IP module. This case does not need
  it - the traffic is a raw source above the MAC interface - but it means the stack above has never
  been run, and a case that put IP on top would be the first to do it.
* **Carrier sense at the threshold**, where open item 15's `>` versus `>=` difference between carrier
  sense and the error-correction stage lives.
* **An optimised build.** Open item 28: nothing in this module's tree has ever been built optimised,
  and `sim/docs/validation.md`'s measurement rule means a figure from a development build and a
  figure from a shipping build differ by about thirty times in cost. That bounds how long a wireless
  case can run, and it is why the window is 90 s.

## 10. What this case would add, and what it would honestly establish

Thirteen statistics: ten exact, three distributional, one of the three with a closed form from the
standard. It would be:

* the project's **first comparison of a wireless model of any kind** - this module has never been
  compared against the reference simulator at all (open item 2: a VM run was attempted and no probe
  request was consumed);
* the first case whose design is driven by **making unknown stages non-decisive** rather than by
  choosing an operating point where a mechanism is exercised. That is a different kind of case
  argument and it should be read as such;
* and a case that establishes exactly three things: that the two sides agree on the distributed
  coordination function's **backoff distribution** (against each other and against the standard),
  that they agree on **what a clean link delivers** - every frame, once, acknowledged, with one
  attempt - and that they agree or disagree on the **transmission-delay arithmetic** by a measured
  amount.

What it would not establish is anything about a radio. That is a fact about what is in the
installation and not about this project's wireless module, and it is recorded here so that nobody
designs a propagation comparison against a library that does not contain the propagation code.
