# Case specification: `arp-resolution-and-ageing`

**This file is a specification, not case notes.** No `ValidationCase` for `arp` exists, there is no
runner and no reference file of any kind. What follows is what the case will be, written before any
reference data exists.

Status: **specified, not yet measured.** `state = CaseState::Pending`.

**Clean room.** What is said below about the reference simulator is a statement about statistic
names, attribute names, registration-call counts, process-model counts, default values and file
kinds - facts - read off the read-only installation at `/home/user/opnet_std/std/`. No source text,
comment or documentation prose of that installation appears here or anywhere under `sim/`.

---

## 1. The fact that shapes this entire specification

**ARP registers no statistic, on either side.** Not one.

* The installation's ARP process model's C body contains **zero** statistic-registration calls, and
  no `ARP`-prefixed statistic-group literal exists anywhere in the whole installation.
* Our module registers none either, by design. `sim/modules/arp/include/netlab/arp/ip_arp_v4.hpp`
  says so in as many words, and the twenty-two-field `ArpCounters` struct beside it exists "for
  tests and tracing, never as a result channel". `sim/docs/arp.md` repeats it, and
  `sim/docs/spec-ethernet-arp.md` section 15 item 22 states it as a numbered finding.

So the two sides agree perfectly about ARP's statistics, and that agreement is worth nothing,
because the agreed set is empty. **A case that compared "ARP statistics" cannot exist.**

That leaves exactly one honest way to build an ARP comparison, and it is the one this specification
takes: compare the statistics of the layers ARP *moves* - the Ethernet MAC below it and the IP layer
above it - in a scenario constructed so that **the only thing that can account for the difference
between the measured numbers and the numbers a no-ARP scenario would produce is ARP itself.** The
case is then about ARP, through other modules' statistics, and it says so rather than pretending to
read a counter that does not exist.

This is not a weaker kind of case than the others in the catalogue. `ip-forward-chain` compares the
TTL decrement through `IP.Number of Hops`, which is `33 - TTL at delivery`; `eth-switched-lan`
compares the filtering database through `Bridge.Traffic Forwarded (packets/sec)`, because one
forwarded copy per frame is what a working database produces and three would be what a broken one
produces. Both read a mechanism off a statistic that is not about that mechanism. This case does
the same thing twice over.

## 2. The structural gaps, stated before the parameters

**ARP cannot run next to this project's real `ip` module today.** `IpArpV4` requires the adjacent
`protocol = "ip"` process to publish both a module-data registry attribute **and** a type tag naming
the interface-table view it expects. The real `ip` module publishes the registry attribute carrying
its own module id and **no type tag at all**. So ARP placed next to the real `ip` today reaches its
own fatal path - it refuses rather than guesses, which is correct, and it means the stack this case
needs does not assemble. `sim/modules/ip` contains no reference to `netlab/arp` anywhere.

**ARP has never been wired to the real `ethernet` module either.** `netlab_arp` links core, packet,
netaddr and process - not `ip`, not `ethernet` - and every ARP test runs against stub `ip` and `mac`
processes with a parametrised one-way stream delay (`sim/modules/arp/tests/arpnet.hpp`).
`sim/docs/arp.md` still says that `ip` and `ethernet` do not exist yet, which is out of date and is
the first documentation correction this specification asks for.

So `blocked_by` reads: the `ip` module publishes no `IpInterfaceTable` type tag, so ARP next to the
real `ip` takes its fatal path; ARP has no wiring to the real `ethernet` MAC; `netlab_validate`
links neither `netlab_arp` nor - for the stack this case needs - the combination of `netlab_arp`
and `netlab_ethernet`.

Three things have to be built, in this order:

1. an `ip`-to-`arp` adaptation: either `ip` publishes an interface-table view with the type tag ARP
   expects, or ARP learns to accept `ip`'s own module-data record. **This is a decision about which
   module owns the contract and belongs in review, not in a case**;
2. an `arp`-to-`ethernet` wiring so ARP finds a real `protocol = "mac"` neighbour;
3. `netlab_arp` and `netlab_ethernet` on `netlab_validate`'s link line, a runner, a case entry and a
   raised `--require-pass`.

## 3. What the case is

Four stations on four full-duplex 10 Mbit/s links into the four ports of one learning bridge -
**exactly `eth-switched-lan`'s topology**, deliberately, because that case is already captured
against the reference, its geometry is already justified, its reference-side scenario already
exists as an EMA program, and its six compared numbers are already known to agree. Building the ARP
case on top of it means every number this case reads has a known value in the no-ARP case, so the
ARP contribution is a difference against a measured baseline rather than against a prediction.

What changes: above each station MAC sits a real `ip` plus `arp` stack instead of a raw source, and
`s0` sends IP datagrams to `s1` by its **IP address**, so the next hop has to be resolved. The ARP
cache timeout is set short enough relative to the run that the entry expires and is re-resolved many
times inside the measurement window. `s2` and `s3` are addressed by nobody and send nothing.

Three mechanisms then become visible in Ethernet and IP statistics:

* **the broadcast request is flooded and the reply is not.** A learning bridge forwards a broadcast
  frame to every other port and a known unicast to one. So each resolution contributes **three**
  forwarded copies for the request and **one** for the reply, against one per data frame. The
  bridge's forwarded frame rate is therefore a direct, exact reading of how many resolutions
  happened;
* **a station nobody addresses still receives the requests.** `s2` is the control that makes this
  case what it is: in the no-ARP baseline `s2` receives nothing at all and a reduction over its
  window is an error. Here it receives exactly the flooded ARP requests and nothing else, so
  `s2.mac Ethernet.Traffic Received (bits/sec)` is **a pure ARP statistic assembled out of an
  Ethernet one**;
* **the first datagram of each resolution is queued, not dropped.** ARP holds a packet while a
  resolution is pending and sends it when the reply arrives. So the IP-level delivered packet count
  must equal the offered one exactly, and the end-to-end frame delay must contain the resolution
  round trip on one datagram in every cycle and not on the others.

## 4. Two configuration facts that would otherwise gut the case

**`ARP Sim Efficiency` defaults to Enabled, on both sides.** `sim/docs/spec-ethernet-arp.md`
section 14 records that at stock defaults a scenario has **no ARP frames at all**: the efficiency
mode resolves out of a table rather than on the wire. A case that left the default in place would
measure a scenario in which ARP does not exist, and every number would equal its no-ARP baseline.
It is **Disabled on both sides**, and that is the single most important line of the case's
configuration.

**`ARP Sim Efficiency` on our side requires `NetworkConfig::end_lookahead == 0` and ends the
simulation otherwise** (section 15 item 25). This case disables the mode, so the constraint does not
bind - but it is recorded here because it would constrain how a *future* efficiency-mode case may be
partitioned, and because a reader who sets the attribute the other way needs to know.

## 5. The two reference behaviours the operating point has to dodge

`sim/docs/spec-ethernet-arp.md` section 16 adds six findings from the ARP pass. Two of them decide
parameters in section 6, and the first is stated in the spec as a rule about validation scenarios:

**Item 56, the sweep-boundary coincidence.** A packet for an unresolved next hop arriving in the
*same instant* as an ageing sweep produces **two** requests on our side and **one** on the
reference's, because our kernel orders simultaneous events by `(time, priority, source module,
sequence)` and the reference is FIFO by scheduling order. Both are deterministic; the counts differ.
The spec's own conclusion: *a validation scenario must not place traffic on a sweep boundary.* This
case obeys it by construction - the source's instants are offset so that no datagram can ever land
on a whole second, and the sweep period is one second (section 6). That is a parameter choice made
to keep a known ordering difference out of reach, exactly as `eigrp-line-convergence` chooses metric
constants that put two deviations out of reach.

**Item 58, the age truncation.** Entry ages are whole seconds in an `int` while the timer attributes
are doubles, so every assignment and every decrement truncates: a granularity of 2.5 with a timeout
of 600 gives ages 600, 597, 594 and so on. With the granularity set to **1.0** the truncation is the
identity and the entry lifetime is exactly the configured timeout. That is why the granularity is a
declared parameter of this case rather than a default: it removes an arithmetic difference from the
comparison without hiding it.

Three further items that this scenario puts out of reach, recorded so the absence is deliberate:
item 57 (a 0.0.0.0 sentinel creates one dead entry per packet - no such destination here), item 60
(an unused interface has no interface record, no sweep and sends nothing - `s2` and `s3` *do* have
interfaces and do sweep, which is what makes `s2` a usable control), and item 61 (the reply's
sender protocol address is the request's *target* address rather than the interface's primary - one
address per interface here, so the two coincide).

One behaviour that is **not** dodged and has to be declared: the reference produces a reply by
**rewriting the request packet**, so the reply carries the request's packet id (section 15 item 20).
Nothing this case compares reads a packet id, and `sim/docs/framerelay.md`'s determinism review
records the general rule that a packet id must never reach a statistic, a log line or a decision.
But it means a *future* case that compared ARP frames individually would have to account for it.

## 6. The topology and configuration, parameter by parameter

| parameter | our side | reference side | why |
|---|---|---|---|
| stations | 4: `s0`..`s3` | 4 `ethernet_wkstn_adv` nodes | the workstation model names the ARP process - 174 node models in the install do, ARP being present in every IP-over-a-MAC node - and carries a full IP stack above it |
| bridge | 1 learning bridge, 4 ports | the switch node model `eth-switched-lan` already uses | re-used wholesale, including its measured MAC auto-assignment behaviour |
| links | 4 full-duplex 10 Mbit/s, 0.5 us propagation | as `eth-switched-lan` sets them | identical to the baseline case, so every number has a known no-ARP value |
| traffic | `s0` -> `s1` by **IP address**, 1000-bit payload every 0.5 s, first datagram at **40.37 s** | the workstation's generator with a destination IP, `Packet Size` `constant (1000)` **in bits**, `Packet Interarrival Time` `constant (0.5)`, `Start Time` 40.37 | the offset is the point: instants are `40.37 + 0.5k`, which land on `.37` and `.87` of a second and therefore **never on a whole second**, so item 56's coincidence is unreachable. 0.5 s is slow enough that at most one datagram is ever queued behind a pending resolution, which keeps the queue-drop path (and `ArpCounters::queue_drops`) out of the comparison |
| ARP cache timeout | 60 s, set explicitly | the matching `ARP Parameters` entry, set explicitly | short enough that the window contains several complete expire-and-re-resolve cycles, long enough that each cycle contains 120 datagrams and the ARP traffic is a small, exactly countable minority of the frames |
| `Timer Granularity` | **1.0 s** | the same | section 5, item 58: at 1.0 the age truncation is the identity. Our side **ends the simulation** on a non-positive or non-finite granularity (item 24) where the reference would hang; every GUI-producible value passes, and 1.0 is one of them |
| the other four `ARP Parameters` | set to the reference's defaults, explicitly | their defaults | written down rather than inherited, which is `rip-convergence`'s discipline |
| `ARP Sim Efficiency` | **Disabled** | `-"ARP Sim Efficiency" 0` | section 4 |
| gratuitous / proxy ARP, DAD, permanent entries | none - not implemented on our side (item 19) | none configured | out of reach on both sides |
| `s2`, `s3` | present, addressed by nobody, sending nothing | the same | `s2` is the control of section 3. `s3` is present so that the flood is to **three** ports and not two, which is what makes the forwarded-copy arithmetic distinguishable from a unicast's |
| window | `warmup_s` 60.005, `duration_s` 600.005 | `-duration 600.005` | 540 s of window, starting after the first resolution and well after the model has settled. Neither edge is on a datagram instant (those are at `.37`/`.87`) nor on a sweep instant (whole seconds), which is the rule of `sim/docs/validation.md` section 8 step 4 |
| `partitions` / `threads` | 2 / 2 | n/a | the gate exercises the parallel engine. The bridge and its four stations partition the way `eth-switched-lan` does, and the runner must report what it actually got |
| seeds | 3, with `seeds_arithmetic_ok` filled in | the same 3 | **ARP draws no random number on either side** (section 9), so the seeds prove reproducibility and estimate no distribution. The only draw anywhere in the scenario is the Ethernet MAC's backoff, which a full-duplex switched link never invokes - no collision is possible. Three is the harness's floor |

### The closed forms, and why they are a recurrence rather than a formula

The number of resolutions in the window is **not** `window / timeout`. An entry is created at a
resolution, ages down in whole seconds, is removed by the sweep at its expiry, and the *next*
datagram - up to 0.5 s later - triggers the next resolution. So each cycle is the timeout plus the
fraction of a datagram interval that elapses before the next packet, and the cycle instants walk
forward through the second. The count over any window is exact, identical on every seed, and
computable only by iterating the cycle.

That is not a weakness of the case; it is a consequence of modelling an ageing timer honestly. What
it requires is that **`tests/test_cases.cpp` recomputes the resolution count from the case's own
parameters by running that recurrence**, exactly as it recomputes every other shipped analytic
number, so the checked-in reference cannot drift away from its stated derivation. A case whose
closed form is a loop is still a closed form; a case whose closed form is a comment is not.

## 7. The statistics compared, by registered name and dimension

Every name below is one a real export has already matched, in the `eth-switched-lan` and
`ip-forward-chain` captures. Nothing here is a new naming question, which is unusual and is one more
reason to build this case on that topology.

| # | our key | reference pattern | dimension | exact? | what ARP contributes |
|---|---|---|---|---|---|
| 1 | `sw.eth_switch \| Bridge.Traffic Forwarded (packets/sec) \| sum-per-time` | `...sw.eth_switch.Bridge.Traffic Forwarded (packets/sec)` | packets/s | yes | `datagrams + 4 x resolutions` per window: one copy per data frame, **three** for each flooded request, one for each unicast reply |
| 2 | `sw.eth_switch \| Bridge.Traffic Forwarded (bits/sec) \| sum-per-time` | `...(bits/sec)` | bits/s | yes | the same frames weighted by size, which separates "the wrong number of ARP frames" from "the wrong ARP frame size" |
| 3 | `s2.mac \| Ethernet.Traffic Received (bits/sec) \| sum-per-time` | `...s2.mac.Ethernet.Traffic Received (bits/sec)` | bits/s | yes | **everything.** `s2` is addressed by nobody; in the no-ARP baseline this series has no samples at all. Every bit of it is a flooded ARP request |
| 4 | `s3.mac \| Ethernet.Traffic Received (bits/sec) \| sum-per-time` | `...s3.mac...` | bits/s | yes | the same, at a second uninvolved station. Equal to #3 or the flood is not a flood |
| 5 | `s0.mac \| Ethernet.Load (bits/sec) \| sum-per-time` | `...s0.mac.Ethernet.Load (bits/sec)` | bits/s | yes | the data payload plus one request per resolution. Against the baseline's known value, the difference is the request traffic |
| 6 | `s1.mac \| Ethernet.Traffic Received (bits/sec) \| sum-per-time` | `...s1.mac...` | bits/s | yes | the data plus the requests `s1` receives and answers |
| 7 | `s0.ip \| IP.Traffic Sent (packets/sec) \| sum-per-time` | `...s0.ip.IP.Traffic Sent (packets/sec)` | packets/s | yes | the offered datagram rate: the control that says the two scenarios are driven identically |
| 8 | `s1.ip \| IP.Traffic Received (packets/sec) \| sum-per-time` | `...s1.ip.IP.Traffic Received (packets/sec)` | packets/s | yes | **equal to #7.** ARP queues the datagram that triggers a resolution and sends it on the reply; if it dropped it instead, this would be short by one per cycle. The losslessness statement, and the one number that tests the pending queue |
| 9 | `(global) \| Ethernet.Delay (sec) \| mean` | `Ethernet.Delay (sec)` | sec | yes | the mean over a mixture: 120 data frames at the baseline's 244.6 us plus four ARP frames per cycle with their own delays. It is in the list **as the only timing quantity available**, and section 8 says what its band costs |
| 10 | `(global) \| Ethernet.Delay (sec) \| max` | `Ethernet.Delay (sec)` | sec | yes | the worst frame, which is the one whose path through the bridge was longest. Compared with the mean so that a difference confined to a single frame cannot hide inside an average |

#1 is the case's keystone. The coefficient on `resolutions` is **4** and not 2, and it is 4 only
because the bridge floods. That single number carries the resolution count, the flood behaviour and
the reply's unicast delivery at once, and in the baseline case the same statistic reads exactly
`stations / interval` with no ARP term at all - which is the measured value
`eth-switched-lan` already compared and agreed on.

#3 and #4 are, between them, the strongest claim this case makes: two stations that are in no
conversation receive a quantity of traffic that is **entirely** ARP, and the two simulators agree
about how much. There is no other statistic in this installation, on either side, from which an ARP
quantity can be read that cleanly.

### Declared and not compared

| what | why not |
|---|---|
| every ARP statistic | **there are none, on either side.** Section 1 |
| `ArpCounters`'s twenty-two fields | they are not a result channel, by design, and the reference has nothing corresponding to any of them. They are the right thing for `netlab-validate run-stats` to print as derived values for a reader, and the wrong thing to compare - a derived target must have a counterpart on the other side, and these have none |
| `IP.Processing Delay (sec)` | available on both sides and not about ARP: it measures the forwarding CPU, and no station here forwards |
| the first datagram's delay **on its own** | the quantity a reader most wants - the resolution round trip - and it is not separable from a statistic. The Ethernet delay statistic does not distinguish a datagram that waited for a reply from one that did not, and neither side publishes a per-packet series a reduction could filter. #9 and #10 together bound it: the mean contains one queued datagram per 120, and the max is either that datagram or a data frame. Making it directly comparable would mean adding a statistic to one side to serve a comparison, which is the wrong order |
| anything about IPv6 neighbour discovery | kept as three hand-off points on our side (the reference has a separate child process model for it); out of scope |
| the MAC's backoff, deference and collision statistics | a full-duplex switched link has no collisions, which is why `eth-switched-lan` was built this way and why this case inherits it. It also means the one random draw in the scenario is never made (section 9) |
| HSRP virtual addresses, group interfaces, dual-MSFC "ALT" interfaces | hooks only or absent on our side (`spec-ethernet-arp.md` section 17) |

## 8. The bands, and where each number comes from

* **#1-#8, the exact rates**: `EquivalenceBand{.absolute = 1e-9, .relative = 1e-12}`, the suite's
  standing band for a rate that is an exact integer count divided by an exact window length. Every
  count here is a whole number of frames or datagrams and the window is 540 s. The band sits nine
  orders above the single rounding and far below one frame in 540 s (1.85e-3 frames/s, and the
  smallest ARP effect - one resolution - is 4 frames, 7.4e-3 frames/s). `eth-switched-lan` compares
  five of these six names with this band already.
* **#9 and #10, the two delay reductions**: `EquivalenceBand{.absolute = 2.3e-13}` s. The
  derivation is the one `ptp-link-throughput-delay` established and `eth-switched-lan` reuses: the
  reference forms a frame delay as the difference of two absolute simulation times held as doubles,
  so one sample carries up to `ulp(t)` of rounding and the difference of two window means is
  bounded by `2 * ulp(duration_s)`. For `duration_s` = 600.005, which lies in [512, 1024), `ulp` is
  `2^-43` = 1.1369e-13 s, so the bound is 2.274e-13 s and the declared band is **2.3e-13 s**. Ours
  is a difference of two int64 picosecond instants and contributes nothing, which is why the bound
  is the reference's alone rather than twice it. No relative term: the noise is `ulp(TIME)` and has
  nothing to do with the size of the delay. **`tests/test_cases.cpp` must pin this against the
  case's own `duration_s`**, so that lengthening the run without widening the band is a build
  failure - which is exactly what the two ethernet cases already do with their 3e-14.

Note what the delay band does **not** buy. It is numerical noise, not a modelling tolerance, so #9
and #10 are asking whether the two sides compute the *same* mixture of 120 data frames and 4 ARP
frames per cycle to the last bit. That is a strong question and the right one, and it is also the
comparison most likely to come back as a real disagreement, because the ARP frame's size and the
instant it is submitted are both things the two implementations could differ about by a hair.
**A failure at #9 with #1 and #2 passing would say the frames are the right number and the right
size but are being submitted at different instants**, which is a genuinely useful thing for a case
to be able to say.

## 9. Randomness

**None, on either side.** A scan of the installation's ARP process model for a distribution draw
returns zero hits. `sim/docs/arp.md` states the same for ours - no backoff, no jitter, no
distribution - and asserts it with a test that changes the seed and checks that nothing changes.

The scenario has exactly one potential draw anywhere in it, the Ethernet MAC's backoff, and a
full-duplex switched link cannot collide, so it is never made. (`spec-ethernet-arp.md` section 16b
item 6 records that an ARP-over-Ethernet case on a *shared* medium would inherit the MAC's backoff
draws, which come from the per-process stream on our side against the reference's single default
stream, and would therefore be statistical. That is a reason to build this case on a switched LAN
and not a coaxial one, and it is why `eth-coax-bus-csmacd`'s topology was not chosen.)

So every compared number is exact, every seed produces the same number on each side, and the seed
list is three with `seeds_arithmetic_ok` filled in. The reproducibility claim is carried by
`netlab-validate determinism`, which compares bit for bit across partition and thread counts, and
not by a seed sample that would be three copies of one number.

## 10. What makes this case inconclusive rather than failing

* **Fewer than two replications on either side.**
* **Any non-zero spread on either side.** With an asserted-deterministic model, spread means the
  premise is broken. The first thing to check is whether a datagram landed on a sweep boundary after
  all - which would be item 56 firing, and which the parameter choice of section 6 is designed to
  make impossible but does not *prove* impossible on the reference side, whose sweep phase is its
  own.
* **`s2` and `s3` disagreeing with each other on the same side.** #3 and #4 should be identical
  within one simulator; if they are not, the flood is reaching the two ports differently and the
  comparison across simulators is comparing two different behaviours.
* **A compared number equal to its no-ARP baseline.** That is the signature of `ARP Sim Efficiency`
  still being Enabled on one side, and it is a configuration failure that looks like agreement if
  both sides have it. The case must assert a **minimum** resolution count - at least one per
  timeout-length of window - as a sanity condition, and report inconclusive rather than pass when it
  is not met. This is the single most likely way for a first capture of this case to produce a green
  report that means nothing.
* **A delay difference above 2.3e-13 s with #1 and #2 passing.** The honest reading is "the frames
  agree and the instants do not", which is a finding about submission timing and not a verdict about
  ARP; it should be written up as a numbered issue the way `ptp-link-throughput-delay`'s N-V2 was,
  and the delay targets held back until it is understood.

What would make it **fail**: a forwarded-copy count that differs (the flood is wrong, or the
resolution count is wrong), `s2`'s received traffic differing (the request is the wrong size or is
sent a different number of times), or #8 falling short of #7 (a datagram was dropped during a
pending resolution where the other side queued it).

## 11. What the case does not test

* **ARP on a shared medium.** Switched and full duplex by construction, for the reason in section 9.
  A coaxial-segment ARP case would be statistical and would mix ARP's behaviour with the MAC's
  backoff; it is a different case.
* **The ARP request retry path and a resolution that fails.** Every target here answers, so
  `entries_failed` stays zero and the retry timer never expires. A case with an unreachable next hop
  is the one that tests it, and it is worth writing: the number of requests before giving up is a
  pure ARP parameter and would show in #1 and #3 with no other term in it.
* **The pending-queue overflow.** The 0.5 s datagram interval guarantees at most one queued packet,
  so `queue_drops` stays zero. A faster source would test it and would also complicate every closed
  form.
* **Gratuitous ARP, proxy ARP, duplicate-address detection and permanent entries** - none
  implemented on our side (item 19).
* **The efficiency mode itself**, which is Disabled here and which is what the reference and this
  project both do by default. That is a real gap: the shipped default behaviour of both simulators
  is the one this case switches off. A second case with the mode **on** would compare the opposite
  configuration, and under it the expected result is that *every* number equals its no-ARP baseline
  on both sides - which is a comparison worth making precisely because it is the default.
* **The age-truncation arithmetic** (item 58), removed from reach by setting the granularity to 1.0.
  A case that set it to 2.5 would test it and would need the truncated lifetime in its closed form.
* **The sweep-boundary ordering difference** (item 56), deliberately out of reach, and the one
  known ARP disagreement between the two simulators. It is left untested on purpose: the spec's own
  rule is that a validation scenario must not place traffic on a sweep boundary, and a case that
  ignored that rule would fail for a reason already written down rather than discovering anything.
* **VLAN sub-interfaces** (`vlan_drops`), **lower-layer discovery keys** (item 59) and the
  IPv6 hand-off.

## 12. The reference side

The scenario is `eth-switched-lan`'s with an IP stack and an IP destination in place of a raw MAC
destination, so the generator is a variant of that case's own EMA program rather than a new one -
`nlarp.em.c` beside it under `~/netlab-oracles/opnet/ema/`, taking the ARP timeout and granularity
on its command line. The install has **no `.nt.m` network model anywhere**, so nothing can be
adapted, but `eth-switched-lan`'s generator already solved this topology's two hard parts: the
repaired copies of two damaged installed process models, and the fact that the MAC addresses are
auto-assigned (both recorded in that case's notes, and both re-used here unchanged).

Simulation attributes:

    -"ARP Sim Efficiency" 0

and nothing else: there is no routing protocol, no application framework and no default in this
scenario that reaches a compared number. That is the same minimal command line
`ptp-link-throughput-delay` uses, and for the same reason.

All ten compared statistics are reachable through the probe route; six of them have already been
matched by a real export in the `eth-switched-lan` capture, which is the strongest thing that can be
said about a pattern before a capture.

## 13. What this case would add, and the honest summary of what it is

Ten statistics, all exact, about a protocol that publishes none of them. It would be:

* the first case in the catalogue that tests a protocol **entirely through other modules'
  statistics**, and the first whose compared set is justified by subtraction from a previously
  captured baseline;
* the first to put a real `ip` plus `arp` plus `ethernet` stack together at all - which is why two
  thirds of the work is the wiring of section 2 and not the case;
* and a case whose main result, if it passes, is narrow and worth having: that two simulators agree
  about how many frames an address resolution costs, how big they are, who receives them, and that
  the datagram which triggered the resolution is not lost.

What it would **not** be is a measurement of ARP's statistics, and no amount of work on this case
will make it one. That is a fact about the reference model, recorded here once so that nobody looks
for those statistics again.
