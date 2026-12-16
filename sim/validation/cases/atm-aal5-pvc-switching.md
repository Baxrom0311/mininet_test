# Case specification: `atm-aal5-pvc-switching`

**This file is a specification, not case notes.** No `ValidationCase` for `atm` exists, there is no
runner and no reference file of any kind. What follows is what the case will be, written before any
reference data exists.

Status: **specified, not yet measured.** `state = CaseState::Pending` until the four mechanical
additions of section 10 are made; nothing structural blocks it.

**Clean room.** What is said below about the reference simulator is a statement about statistic
names, attribute names, registration mechanisms, process-model counts, default values and file
kinds - facts - read off the read-only installation at `/home/user/opnet_std/std/`. No source text,
comment or documentation prose of that installation appears here or anywhere under `sim/`.

---

## 1. The structural gap, stated first, with the numbers

The reference's `atm/` tree holds **21 process models**. This module implements **two**:
`atm_switch` and `atm_uni`. Its `lane/` tree holds five more and its `pnni/` tree eight, so the ATM
suite as a whole is 34 process models against our two.

That ratio is not the measure of the gap, because our two are not thin. Between them they cover, in
whole or in part, **five** of the twenty-one - the switch fabric, the ATM layer's delay statistics,
the port serialisation, AAL5 segmentation and reassembly with its delay statistics, and part of the
AAL dispatch - and the IP-over-ATM interface is covered as a static next-hop-to-VC table inside
`atm_uni`. The traffic source and sink are stood in for by the `process` module's own textbook
models, exactly as `mm1-queue` stands in for the reference's.

What has **no counterpart whatsoever** is the other sixteen, and they group into six areas:

| area | reference process models with nothing on our side |
|---|---|
| UNI/NNI signalling, SVCs, call control | six |
| SSCOP (the signalling AAL) | one |
| ATM routing | one |
| SPVC/PVx configuration | one, plus one more in the shared utilities tree |
| AAL1, AAL2, AAL3-4 | three |
| background traffic | one |
| LANE | all five |
| PNNI | all eight |

Plus ILMI (beyond reserving the VCI), ATMARP, inverse multiplexing, the ATM gateway, connection
admission control, and the ATM cloud device as a single-node abstraction.

**A case cannot compare any of that, and this specification does not pretend to.** What it compares
is the data plane of a permanent virtual circuit: the cell, the AAL5 PDU, the port serialisation
and the switch's translation. That is what our two models are, and it is a real and worthwhile
comparison - it is the same scope relationship `eth-coax-bus-csmacd` has to the whole 802.3 model
suite.

## 2. The statistic names are not the problem; the quantities are

Every one of our 39 ATM statistic names is a reference name. Twenty-five of them appear in the
installation as **joined** `Group.Name` literals - seventeen in a shared C header, two in the AAL5
connection process model and its C body, six in the switch process model and its C body (one of
those also in three cloud node models). The remaining fourteen appear as **(group, name) pairs**,
which is what a dimensioned registration produces, because it passes the group and the name as
separate arguments and the joined string therefore never exists in the file: five `ATM Switch.*`
names in the switch model and its node models, and all nine `ATM VC.*` names in a support file and
in eleven to fifteen node models each. `sim/docs/atm.md`'s claim of twenty-five joined literals is
exactly right, its open item 35 was correctly withdrawn, and **nothing in this module's statistic
vocabulary is invented.**

So the work of this specification is not naming. It is deciding which of those thirty-nine names
denote the **same quantity** on both sides, and the answer is: fewer than half. The rest of this
section is that triage, because a case that listed a name on the strength of its being attested
would be the exact mistake `sim/docs/validation.md` section 11 warns about.

### Never comparable, whatever the scenario

| name(s) | why |
|---|---|
| `ATM Switch.Cell Latency (secs)` | **a different quantity under the same name.** On the reference side it is an *input*: a value drawn from the `ATM Cloud Cell Latency (secs)` distribution attribute and stretched to keep the port FIFO. On ours it is a *measurement*, from input arrival to last bit out. Open item 21. Comparing the series would be comparing a draw against a measurement |
| the nine `ATM VC.*` names | declared in our `stats.hpp` and **never registered and never written** - a search of the whole of `sim/` finds them only there and in the module document. Open item 10. A reduction over a series that does not exist is an error, not a zero |
| `ATM.<CLASS> Cell Loss Ratio`, over a path of more than one switch | **the denominator is per switch on our side and network-wide on the reference's**, so over an N-switch path ours is about N times too small. Open item 19, found independently by two reviews, and not fixable without a cross-partition mutable counter the determinism contract forbids. The scenario of section 4 has **one** switch, which is how this case reaches the statistic at all |
| `ATM.<ANY> Delay Variation`, where a host terminates more than one connection per class | **the samples accumulate per terminating host and per class on our side, per call on the reference's.** Open item 20. The scenario of section 4 gives each host exactly one connection in one class, which is how this case reaches these at all |
| any dimensioned `ATM Switch.*` at a granularity finer than a port | **ours is dimensioned per port, the reference's per queue**, and its dimension string names the port, the buffer pool and the queue index. Open item 21. With one service category and one VC per port the two collapse to the same thing - but the *index mapping* still has to be measured before a pattern can be written; see section 6 |

### Comparable only at an operating point that makes a known difference unreachable

This is where the case's design comes from. Four of our open items describe differences that fire
only under load, and the operating point of section 4 is chosen so that none of them can:

* **item 22, the early- and partial-packet-discard thresholds.** Ours are fractions of the whole
  port, compared at-or-above; the reference's are absolute cell counts, compared strictly
  greater-than, against the VC's own queue. A congested multi-VC port discards differently on the
  two sides. *Unreachable here: one VC per port and no congestion.*
* **item 23, an unset peak or sustained cell rate for the CLP=0 flow.** Ours fills it from the
  aggregate; the reference divides by zero and makes every CLP=0 cell non-conforming. *Unreachable
  here: the rate is set explicitly, and the case says so as a parameter rather than relying on a
  default.*
* **item 26, the burst tolerance clamp.** Ours clamps at zero and guards the 0/0; the reference does
  neither. *Unreachable here: the contract is not violated and no policing decision is taken.*
* **item 13, the AAL5 length and CRC check.** We check both; **the reference checks neither**. Under
  loss our delivery count is therefore *lower* than the reference's for the same lost cells.
  *Unreachable here: the scenario is lossless, which is the main reason it is lossless.*

Two more that are out of reach by construction rather than by choice: item 4 (ABR has no
rate-management loop at all on our side, so an ABR VC behaves like a priority UBR VC - this case
uses CBR), and item 25 (the reassembly timeout is an idle check rather than a timer, so a silent
connection never records one - nothing is silent here).

## 3. Why the operating point is the lossless, uncongested one

The same argument `eth-coax-bus-csmacd` makes for its collision-free point, and it holds harder
here:

* every compared number is then **exact**, so a disagreement is a modelling difference and not
  noise, and no band has to be argued statistically;
* the mechanisms that *are* exercised - the 53-octet cell, the AAL5 padding and trailer arithmetic,
  the segmentation and reassembly, the port serialisation at the line rate, the VPI/VCI translation
  through the fabric, and the span of each delay statistic - are exactly the ones whose *definition*
  the two simulators could disagree about;
* and the loaded regime is, per section 2, **where four known structural differences live.** A
  loaded ATM case would not be a comparison; it would be a measurement of items 19, 22, 23 and 13 at
  once, with no way to tell them apart. Writing it would be writing a case that cannot pass.

So: one switch, one PVC per direction, CBR, a constant source, an offered rate far below the line
rate, no policing violation, no discard. The loaded point is **named as not writable today**, which
is the honest form of "future work".

## 4. The topology and configuration, parameter by parameter

| parameter | our side | reference side | why |
|---|---|---|---|
| nodes | 2 ATM hosts (`h1`, `h2`) and 1 switch (`sw`), built through `AtmBuilder` | 2 `atm_station_adv` nodes and 1 `atm4_crossconn_adv` | the station model carries the reference's own traffic generator and sink above the AAL and ATM layers; the cross-connect is the smallest switch node model. **Note what the cross-connect carries**: seven processors, including the signalling, call-control and ATM-routing stack - so even a pure cross-connect has the whole signalling machinery present. This case leaves it present and idle, which is the `ptp-link-throughput-delay` discipline: an idle mechanism is a measurement, an absent one is not |
| links | 2 duplex, `kRateOc3` = 155.52e6 bit/s | OC-3, `interface type` `atm:OC3` | OC-3 is the rate the builder's own constant names and the one the reference's node models list. **There is no link model anywhere in the extracted installation** - not one - so the rate exists there as a name and has to be set numerically by the generator |
| PVC | one in each direction, `h1` <-> `h2`, static cross-connect at `sw`, service category **CBR** | a **hard-PVX** configuration: the per-row incoming and outgoing VPI/VCI pairs installed at configuration time, handled by a dedicated state of the call-control model | this is the crux of the reference-side design and section 9 argues it: a hard PVX installs the cross-connects **with no signalling exchange on the wire**, which is what makes a two-model implementation comparable with a twenty-one-model one at all |
| traffic contract | PCR and SCR for the CLP=0 flow **set explicitly**, well above the offered rate; CDVT at the reference's default | the matching `Traffic Contract` entries | explicit, so item 23 cannot fire (section 2) |
| policing | enabled on both sides and never violated | `Policing Parameters`, whose default is `Disabled` - **enabled here** | left enabled and unviolated rather than disabled, so that the policer is present and measured to be inert. The same choice as the idle signalling stack above |
| AAL | AAL5 | `AAL Parameters` = AAL5 | the only AAL this module implements. AAL1, AAL2 and AAL3-4 have no counterpart (section 1) and the reference registers a second group of delay names for them which section 5 lists as not compared |
| payload | **1000 bytes**, constant | `Packet Size` `constant (...)`; the unit has to be checked against the station's own generator before the capture | 1000 bytes is the knife edge and that is the whole reason for it: the CPCS-PDU is payload + 8 trailer octets = 1008, and `1008 = 21 x 48` **exactly**, so the PDU takes 21 cells with **zero padding**. An off-by-one anywhere in the trailer or padding arithmetic produces 22 cells, which every cell-counting statistic in section 5 would show. A payload that needed padding would test the padding and hide the boundary; this one tests the boundary |
| interval | 0.1 s, constant | `Packet Interarrival Time` `constant (0.1)` | 10 PDUs/s = 210 cells/s = 89 kbit/s of cells, which is 0.057 % of OC-3. Nothing queues, nothing is late, and the port is idle whenever a cell is submitted |
| source start | 1.037 s | `Start Time` 1.037 | offset off every round instant, so no cell submission can coincide with an interval boundary of the policer's own lattice (which is anchored at the process's start time and advanced by integer picosecond division) |
| window | `warmup_s` 10.005, `duration_s` 100.005 | `-duration 100.005` | 90 s of window = 900 PDUs = 18 900 cells, which is plenty for an exact quantity and within the memory bound open item 11 records (about 24 samples and 700 bytes retained per cell, so about 13 MB for this run - against 129 MB for the eight-switch scenario that measurement came from). The 5 ms offset keeps both edges off the source's write instants, which is `sim/docs/validation.md` section 8 step 4 |
| `ATM Sim Efficiency` | our equivalent, off | set off | the same discipline as every other case's efficiency mode: a mode that quiets a protocol once its state settles makes a steady-state window silent |
| `compound_cell_enabled` | off | off | our side has no compound-cell mode at all (open item 6); it changes run time and not results, and it is pinned so neither side is using it |
| `partitions` / `threads` | 1 / 2 | n/a | **1 partition, deliberately.** Open item 32 records that a partitioned ATM run is 1.7 to 10.7 times *slower* than a serial one because the network's end lookahead is zero; the runner must report `RunOutcome::partitions` as 1 and the determinism gate will report the thread configurations only, the way the bus case's does |
| seeds | 3, with `seeds_arithmetic_ok` filled in | the same 3 | **our side draws no random number at all** (section 8) and a hard-PVX scenario with constant source parameters removes every draw from the reference's side too. The seeds prove reproducibility and estimate no distribution; three is the harness's floor |

### The closed forms

One cell is 53 octets, so its transmission time at OC-3 is `424 / 155.52e6` = 2.7263374485596708e-6
s - a figure this module's own IP-over-ATM test already measures. The PDU is 21 cells. The case's
analytic reference assembles the AAL5 delay from the cell time, the cell count, the two link
propagation delays and the switch's own per-cell handling, and the cell delay from the single-cell
terms; **`tests/test_cases.cpp` must recompute both from the case's own parameters**, so the
checked-in numbers cannot drift from the derivation. The exact decomposition depends on where each
delay statistic starts and stops, and that is a property of the two implementations which the first
capture settles, not something this specification should assert in advance - the lesson of
`ptp-link-throughput-delay`'s queuing-delay disagreement, which was two definitions of one name and
took a purpose-built loaded scenario to separate.

## 5. The statistics compared, by registered name and dimension

Our side's owner for a local series is `<node>.<module>` - `h1.atm`, `sw.atm` - and `(global)` for a
global one. The reference's hierarchical name for a probe that names a module is
`<subnet>.<node>.<module>.<group>.<statistic>`.

Two of our registration *scopes* are worth stating because they decide which route reaches them:
the four undimensioned `ATM.*` delay names and the ten per-class delay names are registered **both
locally and globally** by `atm_uni`; the five per-class cell-loss-ratio names are registered
**globally only**, by `atm_switch`.

### Compared

| # | our key | reference pattern | dimension | exact? |
|---|---|---|---|---|
| 1 | `h2.atm \| ATM.AAL5 Delay (sec) \| mean` | `...h2.<aal module>.ATM.AAL5 Delay (sec)` | sec | yes |
| 2 | `h2.atm \| ATM.AAL5 Delay (sec) \| max` | the same | sec | yes |
| 3 | `h2.atm \| ATM.Cell Delay (sec) \| mean` | `...h2.<atm layer module>.ATM.Cell Delay (sec)` | sec | yes |
| 4 | `h2.atm \| ATM.Cell Delay (sec) \| max` | the same | sec | yes |
| 5 | `h2.atm \| ATM.CBR Cell Delay (sec) \| mean` | `...h2.<...>.ATM.CBR Cell Delay (sec)` | sec | yes |
| 6 | `h2.atm \| ATM.Cell Delay Variation \| mean` | `...h2.<...>.ATM.Cell Delay Variation` | sec | yes - exactly 0 |
| 7 | `h2.atm \| ATM.AAL5 Delay Variation \| mean` | `...h2.<...>.ATM.AAL5 Delay Variation` | sec | yes - exactly 0 |
| 8 | `(global) \| ATM.CBR Cell Loss Ratio \| last` | `ATM.CBR Cell Loss Ratio` | ratio | yes - exactly 0 |
| 9 | `sw.atm \| ATM Switch.Traffic Received (packets/sec) [0] \| sum-per-time` | to be settled: see below | cells/s | yes |
| 10 | `sw.atm \| ATM Switch.Traffic Sent (packets/sec) [1] \| sum-per-time` | to be settled | cells/s | yes |
| 11 | `sw.atm \| ATM Switch.Traffic Received (bits/sec) [0] \| sum-per-time` | to be settled | bits/s | yes |
| 12 | `sw.atm \| ATM Switch.Traffic Dropped (packets/sec) [0] \| sum-per-time` | to be settled | cells/s | yes - exactly 0 |
| 13 | `sw.atm \| ATM Switch.Queuing Delay (sec) [0] \| mean` | to be settled | sec | yes - exactly 0 |

#1 to #5 are the delay statistics at the receiving host, and they are the arithmetic of the whole
case: #3 and #4 are one cell's journey, #1 and #2 are twenty-one cells' journey plus reassembly, and
the ratio between them is what says the two sides agree about segmentation. #5 is the same number as
#3 reached through the per-class table, and it is in the list as the test of the class dispatch -
if a CBR connection's cells were accounted under another category, #5 would be empty and #3 would
not.

#6 and #7 are **exactly zero** on both sides, and that is the point: a constant source on an idle
path has no delay variation at all. They are the controls that say the operating point really is
uncongested. A non-zero variation on either side means something queued, and everything else in the
list would then be measuring a different scenario than the one specified.

#8 is likewise exactly zero, and it is the one number that depends on the single-switch choice of
section 2: with one switch on the path, the per-switch denominator and the network-wide denominator
are the same denominator, so open item 19 cannot fire. It is also the number that the reference's
exclusion of signalling and control cells would otherwise have disturbed - and a hard-PVX scenario
has no signalling cells at all, so that half of item 19 is unreachable too.

#9 to #13 are the switch's per-port view, and **their reference-side patterns cannot be written
yet.** Our dimension is the port index; the reference's is a composite of port, buffer pool and
queue index. With one service category and one VC per port the two denote the same thing, but the
*index* the reference's export carries is unknown, and a pattern written from a guess is the one
mistake that makes a capture come back empty - which has happened twice in this project and cost a
whole capture each time. The procedure is the one `ptp-link-throughput-delay` established and
`mm1-queue` followed: **export the `-vector_header` summary of one run first and read the names out
of it.** Until that is done, #9 to #13 carry their analytic references and no `opnet_pattern`, and
the case reports them as `no-reference` rather than guessing.

#12 and #13 are zero-valued controls like #6 and #7: nothing is dropped and nothing queues.

### Declared and not compared

| name(s) | why not |
|---|---|
| `ATM Switch.Cell Latency (secs)` | a different quantity under the same name. Section 2 |
| the nine `ATM VC.*` names | never registered, never written. Section 2 |
| `ATM.RT_VBR / NRT_VBR / ABR / UBR Cell Delay (sec)` and their `Delay Variation` and `Cell Loss Ratio` siblings | no connection in this scenario uses those categories, so neither side writes a sample. Recorded as evidence rather than compared, exactly as `ptp-link-throughput-delay` records its silent reverse direction |
| `ATM Switch.Buffer Usage (packets)` / `(bytes)`, `ATM Switch.Queue Delay Deviation (sec)` | reachable in principle and uninformative here: an uncongested port's buffer usage is at most one cell and its queue-delay deviation is zero. They are the right targets for the loaded case that section 3 says cannot be written today, and listing them here with value zero would inflate the statistic count without adding a claim |
| the reference's `ATM.AAL1 / AAL2 / AAL34 Delay (sec)` and `Delay Variation`, and `ATM.AAL2 Packet Density (%)` | three AALs with no counterpart on our side |
| the reference's **second** delay group, `AAL.AAL1 / AAL2 / AAL34 / AAL5 Delay (sec)` and its `Delay Variation` and `AAL2 Packet Density (%)` | the installation carries the same AAL delay quantities under a second group name. Ours is the `ATM.` form and that is the right one for an AAL5 comparison - but a reference export may carry the `AAL.` form as well, and a capture must not match both and count one quantity twice. `build_reference` refuses a mapping that matches more than one statistic, which is the net; this paragraph is so that it is not surprising when it fires |
| `ATM.Call Blocking Ratio (%)`, `ATM.Call Setup Time (sec)` | the call-control model, which has no counterpart |
| `ATM.Link Cell Loss Ratio` | the ATM layer's own per-link ratio; we register nothing corresponding |
| `ATM.Load (bits)` / `(bits/sec)` / `(pkts)` / `(pkts/sec)`, `ATM.Throughput (...)` x 4, `ATM.Global Throughput (...)` x 4 | registered by the reference's own traffic generator and sink. Our scenario uses the `process` module's textbook source and sink, which register the `Generator.*` and `Traffic Sink.*` names `mm1-queue` compares instead. **A future revision of this case should compare those**, since they are already attested and already matched by a real export - they are left out of the first version so that it compares the ATM layer and nothing else |
| `ATM.Background Traffic Delay (sec)` and its direction-suffixed sibling | the background-traffic model, no counterpart |
| `ATM Switch.Allowed Cell Rate (per call)(Mbps)` | the ABR rate-feedback series. We have no rate-management loop at all (open item 4) |
| `ATM Switch.Traffic Received (cells/sec)` | registered only by the reference's cloud node models, which we do not implement |
| `ATM VC.Total Number of Updates` | a tenth `ATM VC` name we do not even declare |
| the whole `PNNI`, `PNNI Topology Database` and `LANE` groups - two, four and nine names | no counterpart at all; section 1 |

## 6. The bands, and where each number comes from

* **#1 to #5, the delays**: `EquivalenceBand{.absolute = 3e-14}` s, by the derivation
  `ptp-link-throughput-delay` established and both ethernet cases reuse. The reference forms a delay
  as the difference of two absolute simulation times held as doubles, so one sample carries up to
  `ulp(t)` and the difference of two window means is bounded by `2 * ulp(duration_s)`. For
  `duration_s` = 100.005, which lies in [64, 128), `ulp` is `2^-46` = 1.4210854715202004e-14 s, so
  the bound is 2.842e-14 and the declared band is **3e-14 s**. Ours is a difference of two int64
  picosecond instants and contributes nothing, which is why the bound is theirs alone and not twice
  it. No relative term: the noise is `ulp(TIME)` and has nothing to do with the size of the delay.
  `tests/test_cases.cpp` must pin this against the case's own `duration_s`.

  **One caveat specific to this module, and it has to be declared before the capture rather than
  discovered:** open item 29 records that our leaky bucket keeps its state in `double` seconds
  rather than integer picoseconds. That is deterministic, and it is *not* on the path of any delay
  compared here - no policing decision is taken at this operating point - but it is the one place in
  this module where our side carries double-precision time, and if a delay comparison came back just
  outside 3e-14 the bucket is the first thing to look at.
* **#6, #7, #8, #12, #13, the zero-valued controls**: `EquivalenceBand{.absolute = 1e-12}` for the
  two delay variations and the queuing delay (an absolute floor in seconds, far below the 3e-14
  noise floor being meaningless - 1e-12 s is a picosecond, our clock's own resolution, and the
  smallest non-zero value either side can represent for a time); `EquivalenceBand{.absolute = 1e-9}`
  for the cell-loss ratio and the dropped-cell rate. A purely relative band collapses to nothing
  against a reference of zero, which the harness reports as inconclusive with the advice to add a
  floor; these are those floors, declared up front. **The point of each is that any non-zero value
  at all fails**, which is what a control is for.
* **#9 to #11, the switch's cell and bit rates**: `EquivalenceBand{.absolute = 1e-9, .relative = 1e-12}`,
  the suite's standing band for a rate that is an exact integer count divided by an exact window
  length. 18 900 cells over 90 s is 210 cells/s exactly on both sides, and 210 is exact in binary.

## 7. What makes this case inconclusive rather than failing

* **Fewer than two replications on either side.**
* **Any non-zero spread on either side**, which would contradict section 8's determinism claim on
  ours and the hard-PVX argument on theirs. The first thing to check is whether the reference's
  cell-latency draw is active - it is the one draw in its switch model and it feeds a statistic this
  case excludes, but if the `ATM Cloud Cell Latency (secs)` attribute is not pinned to a constant it
  may also stretch the port FIFO and move #3.
* **#9 to #13 with no reference pattern.** They are `no-reference` by design until a summary export
  settles the dimension index (section 5). That is a declared gap and is reported as such, not as an
  error.
* **A non-zero `ATM.Cell Delay Variation` or `ATM Switch.Queuing Delay`.** Something queued; the
  operating point is not the one specified; nothing else in the list is a comparison until it is
  understood.
* **An export that matches two statistics.** The `ATM.` / `AAL.` duplication of section 5 is the
  live risk; `build_reference` refuses it and names it.
* **21 cells per PDU on one side and 22 on the other.** This is the single most informative way
  this case can fail and it is worth saying which verdict it should produce: the cell rates #9 to
  #11 would differ by 1/21 = 4.8 %, far outside their band, and #1 would differ by the same ratio.
  That is a **failure**, not an inconclusive - it is the padding or trailer arithmetic and nothing
  else, and the knife-edge payload of section 4 was chosen to make it unmistakable.

## 8. Randomness

**Ours: none at all.** A search of this module's sources and headers for a generator, a distribution
draw or the word random returns nothing. Section 13 of `sim/docs/atm.md` pins it two ways on a
genuinely loaded three-flow, three-switch scenario with losses, discards and tagging: a
byte-identical signature of over 100 kB covering every statistic sample - time in picoseconds, value
as a hex float - across 1, 2 and 4 partitions crossed with 1 and 4 threads, **and the same signature
under two different seeds**. The switch's arrival-time map is keyed by packet id, which is
partition-seeded in the kernel, but is only ever looked up and erased and never iterated, so no id
reaches a value.

**Theirs: four sources, and a hard-PVX scenario with constant source parameters avoids all four.**
The traffic generator draws for its interarrival time, packet size, call interarrival time and call
duration - set to constants here. The switch model draws the cell latency that feeds the statistic
this case excludes - and the `ATM Cloud Cell Latency (secs)` attribute must still be pinned, for the
reason in section 7. The call source, call network and call-control models and the PVx configuration
utility draw for SVC and SPVC setup timing and for load balancing - **none of which a hard-PVX
scenario reaches**, which is the second reason for that configuration beyond the one in section 9.
The background-traffic model draws if it is enabled; it is not.

So both sides are deterministic at this operating point, and the seed list is three with
`seeds_arithmetic_ok` filled in.

## 9. The reference side: the hard-PVX route, and why it is the whole design

The install has **no `.nt.m` network model anywhere** and **no link model anywhere**, so a scenario
must be authored by an EMA program - `nlatm.em.c` under `~/netlab-oracles/opnet/ema/` - and the
OC-3 rate must be set numerically rather than inherited from a named link model.

The question that decides whether this case is possible at all is whether a PVC can be installed on
the reference side **without a signalling exchange**, because our side has no signalling of any kind
and an exchange on the wire would appear in every cell-counting statistic in section 5. The answer
is yes, and the mechanism is a **hard PVX**: a shared interface header declares a hard-PVX
configuration path with per-row incoming and outgoing VPI/VCI pairs, source and destination VPI/VCI,
a type, a QoS class, a traffic-contract pointer, a connection weight, an AAL type and start and stop
times; a dedicated state of the call-control process model handles it, driven by a node attribute
naming the hard-PVX description. The cross-connects are therefore installed **at configuration time
with nothing on the wire**.

Two consequences, both of which belong in the case's `opnet_note`:

1. **The signalling and call-control modules must still be present in the node**, because that is
   where the handler lives. They are present and idle, which is the right state for them - an idle
   mechanism is a measurement that nothing came from it, where a removed one is an absence.
2. **The richer configuration vocabulary is the wrong one for this case.** The shared utilities
   tree's own PVx configuration model carries a much larger attribute set - circuit, origin,
   termination, type, connection name, identifier and weight, requested contract and QoS, cell-delay
   variation tolerance, AAL type, start and deletion times, preferred route, a seed and a
   random-order flag - and the last two of those are draws. The hard-PVX path avoids them.

Attributes the generator has to set, all read off the install: on the switch, `ATM Parameters` with
its `Per-Port Configuration` (port number and name, administrative cost, buffer configuration,
connection limit, queuing scheme - default round robin - buffer size, QoS parameters, trunk type),
`Policing Parameters`, `Fabric Delay`, and **`ATM Cloud Cell Latency (secs)` pinned to a constant**;
on each station, `ATM Application Parameters` (destination address, category, traffic contract, AAL
parameters, arrival parameters, traffic subtype = PVC, peak cell rate) and `ATM Parameters`.

Simulation attributes:

    -"ATM Sim Efficiency" 0

and `compound_cell_enabled` left off. `ATM Dynamic Routing Protocol` and `ATM Routing Stop Time` are
not set: there is no ATM routing in this scenario and none on our side.

## 10. Why this case can be written today

Nothing structural blocks it, which makes `atm` - with `eigrp`, `isis` and `framerelay` - one of the
four modules in this set whose case is only waiting on mechanical work:

* **`AtmBuilder`** builds switches, hosts, links, cross-connects and whole PVCs, and can attach an
  ATM stack to an existing node, which is how IP gets over ATM;
* **a text scenario format** already exists (`scenario.hpp`), with directives for seed, partitions,
  threads, duration, switches, hosts, links, VCs, cross-connects, terminations, sources and sinks,
  and with its error messages pinned to line numbers - which no other module in this set has;
* **IP over ATM runs end to end with nothing stubbed**, through the real `ip` and `udp` modules: a
  1000-byte payload becomes a 1020-byte datagram and 22 cells, arriving after 23 cell times plus two
  propagation delays, and at a 576-byte MTU the same payload costs 23 cells because each fragment is
  its own CPCS-PDU. (This case deliberately does **not** use that path: putting IP in the middle
  would add the IP header to every closed form and make a 21-cell PDU a 22-cell one, which blunts
  the knife edge of section 4. An IP-over-ATM case is a good second one.)

Four additions: `netlab_atm` on `netlab_validate`'s link line, one `case_atm_*.cpp` with a runner
registered in `builtin_runners()`, one entry in `cases.cpp`, and `--require-pass` raised by eight -
the thirteen targets less the five that start as `no-reference`.

Two of the module's own open items look like blockers and are not: items 8 and 9, the absence of CLI
integration and of `netmodel` node and link types, block `netlab run` and `netlab info`, **not**
`netlab-validate`, whose cases build a `process::Network` directly and dump it through
`Network::write_results`. Unlike `framerelay`, this module registers no CLI plugin at all.

## 11. What the case does not test

* **Everything in section 1's table**: signalling, SVCs, SPVCs, call control, SSCOP, ATM routing,
  AAL1/2/3-4, LANE, PNNI, ILMI, ATMARP, inverse multiplexing, the gateway, connection admission
  control and the cloud device. Sixteen of twenty-one process models in the `atm/` tree and all
  thirteen of `lane/` and `pnni/`.
* **The loaded regime, and therefore the policer, the discard ladder and cell loss as a
  phenomenon** - for the reason in section 3: four known structural differences live there and a
  loaded case could not tell them apart.
* **ABR rate feedback.** No resource-management loop exists on our side at all; our EFCI marking is
  unconditional where the reference treats EFCI and the explicit-rate scheme as two settings of one
  attribute (open item 4).
* **Eight of the nine policing schemes.** Only CBR and one VBR variant are known to run end to end
  (open item 17); this case uses CBR and asserts nothing about the rest.
* **The physical layer.** No cell-level link model, no SONET or SDH overhead, no idle cells, no
  header-error-control computation (open items 15 and 12), and no OAM of any kind - no generation,
  termination, continuity check, loopback, alarm indication or performance monitoring.
* **Weighted fair queueing or deficit accounting.** Our weighted round robin counts cells (open item
  16); nothing here contends, so nothing is scheduled.
* **The reassembly timeout** (open item 25) and the **AAL5 length and CRC check** (item 13), both of
  which need a lost cell, which this scenario does not have.
* **Multiple connections per host per class**, which is what would bring open item 20 into reach and
  make the delay-variation comparison invalid.
* **More than one switch on the path**, which is what would bring open item 19 into reach and make
  the cell-loss-ratio comparison invalid.
