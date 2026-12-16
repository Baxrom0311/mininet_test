# Case specification: `framerelay-pvc-cir-policing`

**This file is a specification, not case notes.** No `ValidationCase` for `framerelay` exists, there
is no runner and no reference file of any kind. What follows is what the case will be, written
before any reference data exists.

Status: **specified, not yet measured.** `state = CaseState::Pending` until the four mechanical
additions of section 10 are made; nothing structural blocks it.

**Clean room.** What is said below about the reference simulator is a statement about statistic
names, attribute names, process-model counts, default values and file kinds - facts - read off the
read-only installation at `/home/user/opnet_std/std/`. No source text, comment or documentation
prose of that installation appears here or anywhere under `sim/`.

---

## 1. The structural gap, with the numbers

The reference's `frelay/` tree holds **12 process models**. This module implements **two**:
`fr_access` and `fr_switch`. Between them they cover six of the twelve - the FRAD's per-PVC
policing, shaping and seventeen statistics, the FRAD's encapsulation and dispatch, both halves of
the transmission model's subqueueing and serialisation, the switch's DLCI translation, FECN/BECN
marking and discard ladder, and the six cloud statistics borrowed onto the switch so that a switch
can be read as a cloud.

Six have **no counterpart**: the management model that builds the switching tables at run time from
in-band administrative frames, the ATM interworking function, the IP-over-Frame-Relay interface with
its address cache and resolution machinery, the traffic generator, the PVC-configuration utility
(two models), and the GUI bar graph.

The first and the third of those six shape this case more than any statistic does, and sections 2
and 9 are about them.

## 2. The statistic names are not the problem at all

**All thirty-five of our Frame Relay statistic names are attested verbatim in the installation**, as
joined `Group.Name` literals, with zero misses: the seventeen per-PVC names in the FRAD connection
process model and its C body, the twelve network-wide names in a shared C header, the six cloud
names in the cloud switch process model. Node-model promotion corroborates the per-PVC and cloud
sets under the matching group fields.

And the converse holds too. An exhaustive scan for `Frame Relay`-prefixed names across the
installation's Frame Relay, shared-include, IP and ATM trees returns **exactly those thirty-five and
nothing else**. Our coverage is 100 % and exact in both directions - the only module in this
specification set of which that is true.

What that scan also establishes is a **negative result worth more than the positive one**: the
reference has **no per-PVC drop count, no DE-tagged frame count, no FECN or BECN *count*, and no
queue-size statistic.** Loss appears only as a `Residual Error Rate`; congestion only as 0/1
*status* series. Our module's own `PolicerCounters`, `AccessPvcCounters` and `SwitchCounters` are
module counters and deliberately **not** statistics, which is why no invented name ever reaches our
output. A case therefore cannot compare "how many frames were tagged"; it has to compare the status
series, and section 5 shows how a mean reduction over a 0/1 status series turns it into exactly that
count.

## 3. What is not comparable, and the operating point that follows

`sim/docs/framerelay.md` records nine numbered deviations and fourteen open items. Five of the
deviations decide what this case can contain.

### Not comparable in any scenario

| name(s) | why |
|---|---|
| `Frame Relay.Residual Error Rate` | **three differences at once.** It is per module on our side and network-wide on the reference's (FR-D3); it is written **on a drop** here and **when a FRAD receives a frame** there (FR-D8), so the sample stream and the last sample differ even when the formula and the counters agree - which they do. Three independent reasons, any one of which would be enough |
| `Frame Relay.Network Congestion Status` | per module rather than network-wide (FR-D3), so with more than one switch the series interleaves one step function per switch; and written **on change** here against **per arriving frame** there (FR-D5), which differs in sample count though not in value |

### Comparable only at an operating point that puts a difference out of reach

* **FR-D4, segmentation.** The reference **fragments**: it holds a per-connection segmentation
  buffer, cuts an oversize packet into maximum-payload pieces and reassembles at the far end. We
  refuse and count. Above `8 x Maximum Frame Size - 72` bits - **32 184 bits** at the reference's own
  4032-octet default - we lose packets it delivers, in several frames, with a larger total charged
  size and a later delivery. (An earlier version of the module document claimed the reference does
  not fragment; that was wrong and is corrected there.) *Out of reach here: the payload is 1000
  bits, three and a half per cent of the limit.*
* **FR-D6, destination-to-DLCI resolution.** Absent on our side, so **IP over Frame Relay works with
  exactly one PVC per access module** and a hub-and-spoke cloud with several PVCs on one router port
  is not buildable at all. *Out of reach here by construction: one PVC per access module, which is
  also what keeps open item 7 unreachable - see below.*
* **FR-D7, the Tc boundary.** A frame offered at exactly an interval boundary lands in the
  *opening* interval here and the *closing* one there - one frame per boundary, and only when the
  frame beats the timer. *Out of reach here: the frame instants are offset so that none can ever
  coincide with a boundary (section 4).*
* **FR-D9, a zero `VC Queue Size`.** Zero means *unbounded* here and the reference applies the bound
  unconditionally, so zero there would refuse every frame. **This is recorded as not confirmed
  against the reference** (open item 14). *Out of reach here: the size is set to a positive value
  explicitly, so the ambiguity never arises.*
* **FR-D2, SNAP encapsulation.** The 112-bit SNAP form is **ours**; the reference has no SNAP
  fields. Off by default and left off, so the charged overhead is the NLPID form's 72 bits on both
  sides.
* **FR-D1, the DLCI range.** Bounded to 0..1023 here and refused at set; the reference declares the
  field signed with a default of -1 and accepts up to 4096. *Out of reach: every DLCI in this
  scenario is in the low hundreds.*
* **Open item 7, the switch's service discipline** when several subqueues are ready in the same
  instant, which was never established against the reference and which no test here can resolve.
  *Out of reach: one PVC per port means never more than one ready subqueue.*
* **Open item 13, the port line rate.** On our side it is a **module attribute**; the reference
  reads it off the transmitter channel, so a link whose rate differs from the module's silently
  serialises at the module's. *Handled by pinning both to the same value explicitly, which is also
  what makes the two utilization statistics comparable.*

## 4. The topology and configuration, parameter by parameter

Two FRADs and one switch: `a1` - `sw` - `a2`, one PVC in each direction. `a1` offers a constant
stream to `a2` at a rate **above the committed burst and below the committed-plus-excess burst**, so
that within every measurement interval the first frames are forwarded unchanged and the rest are
forwarded with the discard-eligible bit set and **none is discarded**.

That operating point is the design, and the reason for it is the opposite of the one
`atm-aal5-pvc-switching.md` gives for its own. ATM's loaded regime is where four structural
differences live, so that case stays lossless and uncongested. Frame Relay's policer, by contrast,
is a **bit usage counter with completely specified semantics** on our side, pinned by an exhaustive
test over all 1024 DLCI values and all sixteen flag combinations, and the one place it could differ
from the reference - the interval boundary - is removable by a parameter offset. So this case can
and should run **with the policer doing real work**, which makes it the only case in this
specification set that compares a traffic-conditioning mechanism at all.

| parameter | our side | reference side | why |
|---|---|---|---|
| nodes | 2 FRADs (`a1`, `a2`) and 1 switch (`sw`), built through `framerelay::Builder` | 2 `fr_wkstn_adv` (or `fr4_station_adv`) nodes and 1 `fr8_switch_adv` | the switch node model holds exactly the three processors our two cover between them: the management model, the transmission model and the switch; the workstation holds the FRAD manager and the IP interface above a full stack. Section 9 is about what the management model does that we do not |
| links | 2 duplex, 1 544 000 bit/s | matching link rate, set numerically | **there is no link model anywhere in the extracted installation** - not one - so fact F8's six named Frame Relay rate variants cannot be confirmed from it and our `link_types()` table rests on nothing verifiable here. The rate is therefore set as a number on both sides and the named types are not used |
| port line rate | the module attribute set to 1 544 000, **equal to the link** | read off the transmitter channel | open item 13: on our side the module attribute is what serialises. Pinning the two equal is what makes the utilization statistics mean the same thing |
| PVC | one each direction, DLCI 100 (`a1`->`a2`) and 200 (`a2`->`a1`), static hop-by-hop on our side | endpoint-wise through the PVC configuration node; the hops installed at run time by the management model (section 9) | one PVC per access module, which FR-D6 requires and open item 7 benefits from |
| encapsulation | NLPID, 72 charged bits | NLPID | SNAP is ours and is off (FR-D2). The 72 bits are `static_assert`ed against the sum of the field widths |
| payload | **1000 bits**, constant, so the charged frame is **1072 bits** | `Packet Size` `constant (1000)`; the unit must be checked against the station's own generator before the capture | far below the 32 184-bit fragmentation threshold (FR-D4), and chosen so that the arithmetic of section 4's closed forms is legible |
| interval | 0.01 s, constant | `Packet Interarrival Time` `constant (0.01)` | 100 frames/s = 107 200 charged bit/s, which is **1.675 times the committed information rate** below. That ratio is the case |
| CIR / Bc / Be | 64 000 bit/s / 64 000 bits / 64 000 bits | the matching `CIR`, `Bc`, `Be` | `T = Bc / CIR` = **1 s** exactly, so the measurement interval is a round number and the window can be aligned to a whole number of them |
| `Maximum Frame Size` | 4032 octets, the reference's default, declared | its default | below 262 our side **ends the simulation**; 4032 is both sides' default and is written down rather than inherited |
| `VC Queue Size` | positive, explicitly | positive, explicitly | FR-D9 (section 3) |
| source start | **1.00037 s** | `Start Time` 1.00037 | the offset is the point. The interval lattice is anchored at the process's start time and advanced by integer picosecond division, so boundaries fall on whole seconds; frame instants are `1.00037 + 0.01k`, which land at `.00037`, `.01037`, ... `.99037` of a second and **can never coincide with a boundary**. FR-D7 is thereby unreachable, and so is the one place where our two interval-closing paths - the Tc self-interrupt and the lazy close inside `offer()` - can land on the same picosecond |
| `FR Sim Efficiency Mode` | the timer path | **`No Sim Efficiency`** | this is the attribute that decides whether the Tc timer runs or the lazy path does, **so it decides whether FR-D7 is even reachable**, and it must be pinned in any comparison. Pinned to the mode in which the timer runs, which is the path our side's lattice argument is written for |
| congestion | none: the switch's discard ladder never engages | the ladder's six thresholds at their defaults, declared | the switch's buffer is never near `Enable congestion status`, so FECN, BECN and the discard ladder are all inert - which is what makes the two status series exactly zero and usable as controls (section 5) |
| window | `warmup_s` 10.005, `duration_s` 100.005 | `-duration 100.005` | see the alignment argument below. The 5 ms offset keeps both edges off the frame instants **and** off the interval boundaries, which are themselves write instants of the bit-usage counter |
| `partitions` / `threads` | 2 / 2 | n/a | the gate exercises the parallel engine. The builder refuses a zero-delay cross-partition link, so the links carry a positive delay and the case declares it |
| seeds | 3, with `seeds_arithmetic_ok` filled in | the same 3 | **neither the switch model nor the FRAD connection model - the two our two models reproduce - draws a random number on either side** (section 8). Three is the harness's floor |

### The closed forms, and the window alignment that makes them exact

The policer adds a frame's whole charged size to the counter **first**, then discards if the counter
now exceeds `Bc + Be`, else sets the discard-eligible bit if it exceeds `Bc`, else forwards
unchanged. The counter resets at each interval boundary and a discarded frame's bits are never
refunded.

With 1072-bit frames, `Bc` = 64 000 and `Be` = 64 000, in each 1 s interval:

* the cumulative counter after frame *n* is `1072 n`;
* `1072 n <= 64 000` for `n <= 59` (`1072 x 59 = 63 248`), so **59 frames are forwarded unchanged**;
* frame 60 brings it to 64 320, above `Bc` and far below `Bc + Be` = 128 000, so it and every later
  frame in the interval are **tagged**: `100 - 59 = 41` of them;
* the interval's final counter value is `1072 x 100 = 107 200`, which is 83.75 % of `Bc + Be`, so
  **nothing is ever discarded**.

The window is `[10.005, 100.005)`. Each interval's frames run from `.00037` to `.99037`, so the
lower edge at `10.005` **excludes** interval 10's first frame and the upper edge at `100.005`
**includes** interval 100's first frame. One frame out at the bottom, one in at the top, both of them
untagged first-frames-of-an-interval - so the window holds **exactly ninety intervals' worth**:

| quantity | value over the window |
|---|---|
| frames | 9 000 |
| forwarded unchanged | 5 310 |
| tagged (discard-eligible) | 3 690 |
| discarded | 0 |
| charged bits | 9 648 000 |

That cancellation is the reason the window edges are at `X.005` and not anywhere else, and it is
exactly the kind of alignment `sim/docs/validation.md` section 8 step 4 asks a case to argue rather
than stumble into. `tests/test_cases.cpp` must recompute all five numbers from the case's own
parameters.

## 5. The statistics compared, by registered name and dimension

Our side's per-PVC series are registered by `fr_access`, **local and dimensioned by PVC index**, so
the key is `<node>.<module>` with `" [<index>]"` appended to the registered name. The reference's
hierarchical name for a probe that names a module is `<subnet>.<node>.<module>.<group>.<statistic>`.

### Compared

| # | our key | dimension | closed form | exact? |
|---|---|---|---|---|
| 1 | `a1.fr \| Frame Relay PVC.Load (packets/sec) [0] \| sum-per-time` | frames/s | 100 | yes |
| 2 | `a1.fr \| Frame Relay PVC.Load (bits/sec) [0] \| sum-per-time` | bits/s | 107 200 | yes |
| 3 | `a2.fr \| Frame Relay PVC.Throughput (packets/sec) [0] \| sum-per-time` | frames/s | 100 | yes |
| 4 | `a2.fr \| Frame Relay PVC.Throughput (bits/sec) [0] \| sum-per-time` | bits/s | 107 200 | yes |
| 5 | **`a1.fr \| Frame Relay PVC.DE Status [0] \| mean`** | - | **0.41** | yes |
| 6 | `a1.fr \| Frame Relay PVC.Bit Usage Counter [0] \| max` | bits | 107 200 | yes |
| 7 | `a1.fr \| Frame Relay PVC.Bit Usage Counter [0] \| mean` | bits | 54 136 | yes |
| 8 | `a2.fr \| Frame Relay PVC.Delay (sec) [0] \| mean` | sec | assembled from the parameters | yes |
| 9 | `a2.fr \| Frame Relay PVC.Delay (sec) [0] \| max` | sec | the same | yes |
| 10 | `a2.fr \| Frame Relay PVC.Delay Variance [0] \| mean` | - | 0 | yes |
| 11 | `a1.fr \| Frame Relay PVC.Outbound Utilization [0] \| time-average` | - | 107 200 / 1 544 000 = 6.9430 % | yes |
| 12 | `a2.fr \| Frame Relay PVC.Inbound Utilization [0] \| time-average` | - | the same | yes |
| 13 | `a2.fr \| Frame Relay PVC.FECN Status [0] \| mean` | - | 0 | yes |
| 14 | `a2.fr \| Frame Relay PVC.BECN Status [0] \| mean` | - | 0 | yes |
| 15 | `a1.fr \| Frame Relay PVC.Residual Error Rate [0] \| last` | ratio | 0 | yes |
| 16 | `sw.fr \| Frame Relay Cloud.Traffic Received (packets/sec) \| sum-per-time` | frames/s | 100 | yes |
| 17 | `sw.fr \| Frame Relay Cloud.Traffic Forwarded (packets/sec) \| sum-per-time` | frames/s | 100 | yes |
| 18 | `sw.fr \| Frame Relay Cloud.Traffic Dropped (packets/sec) \| sum-per-time` | frames/s | 0 | yes |

**#5 is the case.** `Frame Relay PVC.DE Status` is a 0/1 series written per frame, and section 2
established that neither side publishes a tagged-frame *count*. A `mean` reduction over the window
turns the status series into exactly that count divided by the frame count:
`3 690 / 9 000 = 0.41` **exactly**. So the one quantity the reference refuses to publish is
recoverable from the one it does publish, by choosing the reduction rather than by adding a
statistic. That is what a reduction is for, and it is the single most valuable line in this
specification.

It also means #5 is a sharp test of the policer's *threshold arithmetic*, not just of its existence:
0.41 depends on `floor(Bc / frame_bits)` = 59, so a comparison that used `>=` where the other used
`>` - which is precisely the difference FR-D4's sibling items describe elsewhere in this module -
would move it to 0.40 or 0.42, nine standard bands away.

**#6 and #7 are the counter itself.** The max is the interval's terminal value and the mean is the
average of `1072 n` over `n = 1..100`, which is `1072 x 50.5 = 54 136`. Between them they say that
the two sides accumulate the same quantity in the same order and reset at the same instants - which
no rate statistic can say, because a rate is invariant to the order within a window.

**#10, #13, #14, #15 and #18 are zero-valued controls.** A constant source on an uncongested path
has no delay variance; an uncongested switch sets no explicit congestion notification; a policer
below `Bc + Be` discards nothing. Each exists so that a non-zero value fails the case rather than
quietly changing what every other number means.

**#16 to #18** are the six cloud statistics our switch registers, read at the only switch. They are
the switch's own accounting against the two FRADs', and #17 against #16 is the translation working:
one forwarded frame per received frame, no duplication, no loss.

### Compared only after one question is settled

| # | our key | the question |
|---|---|---|
| 19 | `(global) \| Frame Relay.Delay (sec) \| mean` | our eleven network-wide names are registered **by `fr_access`**, i.e. by each access module. Whether two access modules' registrations collapse to one series, as a comparable global must, or produce a per-module one, is the same question `sim/docs/spec-ip-multicast.md` correction 29.7 answers for the multicast module - where N registrations of one name collapse to one handle and one series **per module**, making a two-interface router's counter the sum of both interfaces. **If the same holds here, these are not globals and are not comparable.** The check is one `netlab-validate run-stats` away and must be made before the target is written |
| 20 | `(global) \| Frame Relay.Throughput (bits/sec) \| sum-per-time` | the same question |

They are listed rather than quietly dropped because they are the only end-to-end aggregate the
module publishes, and because the answer is cheap to get. If the answer is unfavourable the case
carries eighteen numbers rather than twenty.

### Declared and not compared

| name(s) | why not |
|---|---|
| `Frame Relay.Residual Error Rate`, `Frame Relay.Network Congestion Status` | section 3: FR-D3, FR-D5 and FR-D8. The formula and the counters agree; the scope and the sample stream do not |
| `Frame Relay.Delay Variance`, `Frame Relay.Load (bits)` / `(bits/sec)` / `(packets)` / `(packets/sec)`, `Frame Relay.Throughput (bits)` / `(packets)` / `(packets/sec)` | the same aggregation question as #19 and #20, and nothing they would add that the per-PVC series do not already say at this operating point |
| `Frame Relay PVC.Load (bits)` / `(packets)`, `Frame Relay PVC.Throughput (bits)` / `(packets)` | the cumulative forms of #1 to #4. A `sum` reduction over them is the same number as `sum-per-time` x window, so comparing both would be comparing one quantity twice - which `ptp-link-throughput-delay` does deliberately where each would move under a different defect, and these would not |
| `Frame Relay Cloud.Packet Latency (sec)` | the cloud's own latency series. Our switch registers it so that a switch can be read as a cloud, and on the reference side the cloud node model's latency is a **draw** from a distribution attribute (section 8) - the same input-versus-measurement trap as ATM's cell latency. This case uses a switch node and not a cloud node, so neither side's cloud latency is in play; the name is excluded so that a future cloud case starts from the knowledge that it is not comparable |
| `Frame Relay Cloud.Traffic Received (bits/sec)`, `Traffic Forwarded (bits/sec)` | the bit-counting twins of #16 and #17, adding nothing when the frame size is constant and already pinned by #2 and #4 |

## 6. The bands, and where each number comes from

* **#1 to #4, #6, #7, #16 to #18, the exact counts and rates**:
  `EquivalenceBand{.absolute = 1e-9, .relative = 1e-12}`, the suite's standing band for a count or a
  rate that is an exact integer divided by an exact window length. 9 000 frames over 90 s is 100
  frames/s exactly and 9 648 000 bits over 90 s is 107 200 bit/s exactly; both are exact in binary.
* **#5, the discard-eligible fraction**: `EquivalenceBand{.absolute = 1e-9}`. The value is
  `3690 / 9000`, which is **not** exact in binary (0.41 has no finite binary expansion), so the
  quotient carries one rounding on each side and the difference of two window means is bounded by a
  few `ulp(0.41)` = a few times 5.6e-17. 1e-9 is eight orders above that and eight orders below the
  smallest real effect: one frame's worth of tagging is `1/9000` = 1.1e-4. A band between the noise
  and the smallest real effect, by eight orders either way - the same shape of argument
  `ptp-link-throughput-delay` makes for its utilization band.
* **#8 and #9, the delays**: `EquivalenceBand{.absolute = 3e-14}` s. The derivation is the one
  `ptp-link-throughput-delay` established: the reference forms a delay as the difference of two
  absolute simulation times held as doubles, so one sample carries up to `ulp(t)` and the difference
  of two window means is bounded by `2 * ulp(duration_s)`. For `duration_s` = 100.005, in [64, 128),
  `ulp` is `2^-46` = 1.4210854715202004e-14 s, so the bound is 2.842e-14 and the band is
  **3e-14 s**. Ours is a difference of two int64 picosecond instants and contributes nothing. No
  relative term. `tests/test_cases.cpp` must pin it against the case's own `duration_s`.
* **#10, #13, #14, #15, #18, the zero-valued controls**: `EquivalenceBand{.absolute = 1e-12}` for
  the two statuses and the delay variance, `1e-9` for the residual error rate and the dropped rate.
  A purely relative band collapses to nothing against a reference of zero and is reported as
  inconclusive with the advice to add a floor; these are those floors, declared before the capture.
  Any non-zero value at all fails, which is what a control is for.
* **#11 and #12, the two utilizations**: `EquivalenceBand{.absolute = 1e-6}` percentage points, no
  relative term, and **this band has a measured justification specific to this module.** The
  determinism review recorded that rebuilding the whole dependency chain with relaxed
  floating-point flags changes **18 of 12 324 output lines, all of them in
  `Frame Relay PVC.Outbound Utilization`, by one to two units in the last place** - traced to the
  one division by a product, `load_bits / (drate * window)`, in the access model's higher-layer
  handler. That is the honest boundary of this module's reproducibility claim, and it is also the
  noise floor this band has to clear: 2 ulp of 6.94 is about 1.8e-15, so 1e-6 sits nine orders
  above it. It sits about three orders **below** the smallest difference that could mean anything -
  one frame's worth of busy time in the window is `1072 / (1.544e6 x 90)` = 7.7e-6 of the link,
  i.e. 7.7e-4 percentage points. A band between the noise and the smallest real effect, by orders
  either way.

## 7. What makes this case inconclusive rather than failing

* **Fewer than two replications on either side.**
* **Any non-zero spread on either side.** Both sides are deterministic at this operating point
  (section 8); spread means the premise is broken, and the first thing to check is whether the
  reference's traffic generator is drawing rather than using constants.
* **#19 and #20 before the global-aggregation question of section 5 is answered.** They are reported
  as `no-reference` until then rather than compared against a number whose scope is unknown.
* **A non-zero FECN, BECN, delay variance, residual error rate or dropped-frame rate.** The switch
  is congested, or something was lost; nothing else in the list is a comparison until that is
  understood.
* **Frames appearing on the links before the source start.** That is the signature of the
  reference's administrative-frame exchange (section 9), and it has to be *measured* to be inside
  the warm-up rather than assumed. If any of it reaches the window, #16 to #18 are contaminated and
  the right report is inconclusive naming the count.
* **A `DE Status` mean of 0.40 or 0.42.** Technically this is a *failure* and not an inconclusive -
  it is nine orders outside the band - and it is called out here because it is the most informative
  failure this case can produce: it means the two sides' policers disagree about the comparison at
  the threshold, by exactly one frame per interval, which is the whole content of a leaky-bucket
  implementation.

What would make it **fail**: the tagged fraction differing, the bit-usage counter's mean or max
differing, a frame rate differing, or a delay outside 3e-14 s.

## 8. Randomness

**Ours: none.** The determinism review states it and a search confirms it: no generator, no
unordered container, no sort by pointer or address, no hash ordering, no wall clock, no cached
value, no floating-point accumulation whose order changes with partitioning. The evidence is a
fourteen-node, eight-PVC, two-bottleneck scenario dumped as 22 modules, 272 series, 11 640 samples
and 299 678 bytes at seventeen significant digits, built four ways and run nine ways each -
**thirty-six byte-identical digests**. The one qualification is the relaxed-floating-point result
quoted in section 6, which moves eighteen utilization samples by one to two ulp and nothing else.

The kernel gives each partition its own packet-id generator seeded from the partition number, so
packet ids **are** partition-dependent by design; the module never writes an id into a statistic, a
log line or a decision, and the review's own digest deliberately leaves the receive log's id field
out.

**Theirs: four draw sites, and this scenario reaches none of them.** The traffic generator draws for
its interarrival time and size - set to constants here. The cloud switch model draws a packet
latency and a packet discard ratio - **avoided entirely by using a switch node rather than a cloud
node**, which is the second reason for that choice after section 5's. The shared support layer has
one uniform draw. The FRAD manager and the management model include the distribution support and
make no draw of their own.

**Neither the switch model nor the FRAD connection model - the two our two models actually
reproduce - draws a random number at all.** That is worth stating beside the ATM case's opposite
finding: an ATM data-plane comparison cannot be made fully deterministic on both sides unless the
cell-latency attribute is pinned and the matching statistic excluded, and a **Frame Relay one can**,
with no exclusions.

## 9. The reference side, and the one real asymmetry

By program: an EMA generator `nlfr.em.c` under `~/netlab-oracles/opnet/ema/`. The install has **no
`.nt.m` network model and no link model anywhere**, so the topology and every rate are authored.

Attributes the generator has to set, all read off the install: on the switch, `Buffer Capacity (per
port)`, `FR Port Configuration` (port number, port name, buffer size, administrative cost), `Network
Action on DE Frames`, `Switching Rate`, and the six-threshold congestion ladder on the switch
process model (enable congestion status, start discarding DE frames, start discarding all frames,
stop discarding all frames, stop discarding DE frames, disable congestion status) left at its
defaults and declared; on each FRAD, `Maximum Frame Size`, `DLC Identifier`, `FR PVC Connection
Information`, `Frame Relay Traffic Shaping`, `Byte Increment`, `CIR`, and the source and destination
PVC characteristics.

Simulation attribute:

    -"FR Sim Efficiency Mode" "No Sim Efficiency"

### The asymmetry: how a PVC is configured, and the frames that costs

This is the one place where the two sides are configured through **different vocabularies**, and the
case has to be honest about what it costs.

On our side a PVC is a hop: `SwitchTable` maps `(incoming port, incoming DLCI)` to
`(outgoing port, outgoing DLCI)`, declared hop by hop from the model, with
`add_bidirectional` rolling back a half-built pair rather than leaving one direction installed.

On the reference side **there is no attribute anywhere on the Frame Relay switch for a manual
switching table.** A row of the PVC configuration names **endpoints, not ports and DLCIs** - source
node, destination node, source and destination application, incoming and outgoing CIR, Bc, Be,
delay and packet-discard ratio. The per-hop `(port, DLCI) -> (port, DLCI)` rows are then built **at
run time** by the management model, from **in-band administrative frames**, into its switch port-map
descriptor table.

So:

* **the static-PVC behaviour is faithful in effect** - there is no LMI on either side (fact F9), so
  nothing is negotiated and the installed cross-connects are the same ones;
* **but an administrative-frame exchange happens on the reference's wire that our side does not
  model at all**, and it will appear in the reference's first-instants link load.

The case handles that the only way it can: by putting the whole exchange inside the warm-up. The
source starts at 1.00037 s and the window opens at 10.005 s, which leaves nine seconds for the
management model to finish. **That is a prediction and not a measurement**, and it is the first
thing the capture must check - section 7 makes an unexplained frame inside the window an
inconclusive verdict rather than a failure, precisely because this is the expected cause. If the
exchange turns out to be periodic rather than once, the case needs a different answer, and the
honest ones are to compare only the per-PVC statistics (which count a PVC's own frames and not the
management model's) and to drop #16 to #18.

## 10. Why this case can be written today

Nothing structural blocks it:

* **`framerelay::Builder`** adds access devices and switches, attaches them to existing nodes, links
  them duplex (refusing a zero-delay cross-partition link), and exposes the port-to-stream
  convention and the link-rate table;
* **IP over Frame Relay runs end to end** with real `ip` routers over `fr_access` and `fr_switch`,
  one PVC per access module. This case does **not** use that path - putting IP in the middle would
  add the IP header to every closed form - but it is what establishes that the module is wired to
  something real;
* the test harness provides a fully scriptable traffic source above each access module, which is
  the shape a runner's source should take.

Four additions: `netlab_framerelay` on `netlab_validate`'s link line, one `case_fr_*.cpp` with a
runner in `builtin_runners()`, one entry in `cases.cpp`, and `--require-pass` raised by eighteen (or
twenty, if section 5's question resolves favourably).

Two things that are **not** blockers although they look like ones. This module *does* register a CLI
plugin, so `netlab info` lists both models with their attributes, statistics and FSM data - but
neither model carries a `netmodel` process factory, so `netlab verify` says so and `netlab run`
refuses, and a test asserts that absence deliberately. None of that touches `netlab-validate`, whose
cases build a `process::Network` directly. And **there is no text scenario format for this module**,
unlike `atm` - a Frame Relay scenario is C++ only - which costs this case nothing, because every
shipped case builds its model in code anyway.

## 11. What the case does not test

* **Fragmentation**, which the reference does and we do not (FR-D4) - the one deviation in this
  module that loses packets. It is out of reach here by payload choice, and a case that reached it
  would fail by construction; closing open item 11 is a module change, not a case.
* **The in-band administrative-frame mechanism** that builds the reference's switching tables, which
  has no counterpart on our side at all (section 9) - and which this case has to *hide* in a warm-up
  rather than compare.
* **Signalling of any kind, SVCs, LMI, ATM interworking (FRF.5 and FRF.8), FRF.12 fragmentation and
  FRF.3 multiprotocol beyond NLPID and SNAP.** Six of twelve process models, section 1.
* **Destination-to-DLCI resolution** (FR-D6), and therefore any hub-and-spoke topology with more
  than one PVC on an access module.
* **Discard.** The operating point is explicitly below `Bc + Be`, so the third branch of the policer
  - and with it the no-refund rule that makes every later frame in an over-budget interval
  discarded - is never taken. That is a real limit: the no-refund behaviour is a specified and
  tested property of our policer and nothing here checks it against the reference. A second case at
  an offered rate above `Bc + Be` would, and it would run straight into the question of whether the
  reference refunds, which is not recorded anywhere.
* **The switch's congestion ladder**, its FECN and BECN marking as a *mechanism* (both statuses are
  zero here), and the service discipline when subqueues contend (open item 7).
* **Unbounded FRAD port subqueues and their silent overflow** (open item 14), which needs a loaded
  port.
* **The cloud node model** as a node, and the `Frame Relay Cloud.Packet Latency (sec)` series, which
  is a draw on the reference side.
* **The DLCI range above 1023** (FR-D1) and **SNAP encapsulation** (FR-D2), both ours.
* **Run length beyond a few minutes.** Open item 11 records about 49 samples and 2.2 kB retained per
  frame delivered end to end, so **memory binds the run length before processor time does**: 9 000
  frames is about 20 MB, and a ten-fold longer window would be 200 MB. That is a constraint on this
  case's parameters and is why the window is 90 s rather than 900.
