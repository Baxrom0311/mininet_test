# `atm` — ATM: cells, AAL5, switching, traffic management

Library `netlab_atm`, namespace `netlab::atm`, module `sim/modules/atm`.

> **The reference's source was read against this module on 2026-12-18**, the day the
> clean-room rule was lifted, and it produced eleven recorded disagreements: A1-A11 and V3 in
> [`reference-findings.md`](reference-findings.md). That register is machine-checked and can
> only shrink. Anything there not marked VERIFIED is one reading's claim -- read both cited
> sides before acting on it.

The ATM layer and the pieces around it: the 53-octet cell, AAL5 segmentation and reassembly,
VPI/VCI translation through a switch fabric, per-VC queueing with the five service categories,
GCRA policing against a traffic contract, the two process models that make all of it run on
`netlab::process`, a node builder, IP over ATM, and a text scenario format.

Nothing here is copied from OPNET sources, headers, model files or documentation. What is
reproduced deliberately is the vocabulary — statistic names, attribute names, constants and the
shape of the arithmetic — because a results comparison against the reference is meaningless
without it.

**Clean-room check run on this module.** Every string literal of twenty characters or more in
`src/`, `include/`, `tests/` and this document was searched for verbatim in the reference
install's `atm/`, `lane/`, `pnni/` and `include/` trees (11,199,230 bytes scanned), and an
8-gram comparison was run over all of the module's code, comments and this document against the
same trees. Of 271 long literals, 27 occur in the reference: 25 are statistic names, one is
the substring `Cell Delay Variation` of those names, and one is the `Packet Interarrival Time`
attribute of the `process` module's textbook source. All 54 8-gram hits are runs of words inside
the per-class statistic-name tables. There is no prose, code or comment overlap, and no OPNET
text, code or file is in the repository. The check was run from a scratch script, not committed;
the paragraph above is enough to reproduce it.

A review re-ran the same check independently, over the same four trees, before it changed
anything: it counted the long literals slightly differently (334 against 271, a different
threshold for what counts as one string) and reached the same conclusion — every hit is a
statistic name or the `Packet Interarrival Time` attribute, and nothing else overlaps. It then
re-checked its own additions: the literals, identifiers and comments this review added appear
nowhere in the install. The counts above are the builder's and were not re-measured after those
additions, so read them as the shape of the result rather than as a current census.

## 1. What is here, and what runs

| Piece | Header | What it is |
|---|---|---|
| cell and PDU formats | `formats.hpp` | `atm_cell`, `atm_aal5_cpcs_pdu`, `atm_rm_cell` as `netlab::packet` formats |
| constants and enums | `types.hpp` | cell geometry, PT encoding, service categories, traffic descriptor |
| CRC-32 | `crc32.hpp` | the reflected 0xEDB88320 CRC used by the AAL5 trailer |
| AAL5 | `aal5.hpp` | padding arithmetic, PDU build, segmentation, reassembly |
| policing | `gcra.hpp` | the leaky bucket, the UPC schemes, `Policer` |
| connection table | `conntable.hpp` | VP and VC cross-connects, lookup, translation |
| queueing | `queueing.hpp` | per-VC queues, category scheduling, EPD/PPD, EFCI |
| statistics | `stats.hpp` | the reference's statistic names, CLR counters, delay accumulators |
| switch fabric | `switch.hpp` | `AtmSwitch`: lookup, policing, translation, queueing in one testable class |
| process models | `processes.hpp` | `atm_switch` and `atm_uni` as FSM process models |
| builder | `builder.hpp` | `AtmBuilder`: switches, hosts, links, cross-connects, whole PVCs |
| scenario file | `scenario.hpp` | the text format of section 12 |

Two of them are process models and run on `netlab::process` as FSM data tables whose executives
and conditions are bound by name:

| Process model | Role |
|---|---|
| `atm_switch` (`AtmSwitchProcess`) | the switch: one `AtmSwitch` fabric, one server per port |
| `atm_uni` (`AtmUniProcess`) | the ATM-attached host's AAL5 entity and line port |

Everything else is a plain class, callable and testable without a simulation. That split is
deliberate: the cell arithmetic, the padding, the GCRA knife edge and the scheduler are all
pinned by unit tests that need no event loop, and the two process models contain only the wiring.

## 2. The cell

`atm_cell` declares the real header fields, summing to the 40 bits of the five-octet header:

| Field | Bits |
|---|---|
| `gfc` | 4 |
| `vpi` | 8 |
| `vci` | 16 |
| `pt` | 3 |
| `clp` | 1 |
| `hec` | 8 |

and then four modelling fields `port`, `input_vpi`, `input_vci`, `input_port`, declared with
zero bits so they carry a value and add nothing to the size, and a `payload` field of kind
`packet` holding the CPCS-PDU the cell is a piece of.

A cell is always exactly **424 bits**. `make_cell` calls `set_abstract_size(kCellBits)`, so the
figure does not change when the payload field is set. The five-octet header **is** counted in
link load: a port that sends one cell writes 424 bits, not 384. (Fact F1: the reference writes
424.0 to its cloud bits-received and bits-forwarded statistics per cell, and defines its cell
size as 53\*8 and its cell data size as 48\*8.)

The reference carries its header as one 40-bit structure field, with the HEC modelled as an
information element, and carries the same four non-standard modelling members (F2). We declare
the fields separately because this packet module has no structure field, and the sum is the same.

Carrying the whole CPCS-PDU handle in every cell is free: `netlab::packet::Packet` is
copy-on-write, so the twenty-two cells of a 1020-octet datagram share one PDU body.

## 3. Types and constants

`types.hpp` holds the geometry (`kCellBits = 424`, `kCellPayloadBits = 384`, `kCellOctets = 53`,
`kAal5TrailerOctets = 8`, `kAal5MaxSduOctets = 65535`), the VPI/VCI widths and the reserved VCIs
(0 unassigned, 1 meta-signalling, 5 signalling, 16 ILMI, 32 the first user VCI), `Clp`
(`High = 0`, `Low = 1`), the standard three-bit payload-type encoding with the predicates
`pt_is_user`, `pt_is_last`, `pt_is_congested` and `pt_set_efci`, the five service categories in
the reference's order (CBR, rt-VBR, nrt-VBR, ABR, UBR) and `TrafficDescriptor`.

**A deliberate difference.** The reference's payload-type values exceed the declared three-bit
field: it uses 9, 17 and 33 for the start, continuation and end of a packet and masks them with
`& 1` and `& 57` (F6). We use the standard three-bit encoding instead, where the AUU bit is bit
0 and EFCI is bit 1, because the field is three bits wide and a value of 33 does not fit in it.
Everything observable is the same: the last cell of a PDU is the one with the AUU bit set.

## 4. AAL5

### 4.1 The padding arithmetic

```
pdu_data_octets = sdu_octets + 8
pdu_octets      = pdu_data_octets % 48 == 0 ? pdu_data_octets
                                            : (pdu_data_octets / 48 + 1) * 48
cells           = pdu_octets / 48
```

This is the reference's arithmetic exactly (F5), and it is the one piece of the module most
worth getting right, so it is tested against a hand-computed table:

| SDU octets | PDU octets | Pad octets | Cells |
|---|---|---|---|
| 0 | 48 | 40 | 1 |
| 1 | 48 | 39 | 1 |
| 39 | 48 | 1 | 1 |
| 40 | 48 | 0 | 1 |
| 41 | 96 | 47 | 2 |
| 47 | 96 | 41 | 2 |
| 48 | 96 | 40 | 2 |
| 49 | 96 | 39 | 2 |
| 88 | 96 | 0 | 2 |
| 89 | 144 | 47 | 3 |
| 96 | 144 | 40 | 3 |
| 136 | 144 | 0 | 3 |
| 1020 | 1056 | 28 | 22 |
| 1500 | 1536 | 28 | 32 |

and the invariants are then checked for every length from 0 to 200. An SDU of 65536 octets or
more is refused.

Note the shape of it: forty octets of SDU still cost one cell, and forty-one cost two, because
the eight-octet trailer has to go somewhere.

### 4.2 Trailer, segmentation and reassembly

`atm_aal5_cpcs_pdu` has `payload` (packet), `UU` (8), `CPI` (8), `Length` (16) and `CRC` (32) —
the same five fields the reference's format has (F7).

**The reference's AAL5 writes only `payload`, `UU` and the total size.** `CPI`, `Length` and
`CRC` are never written and never checked; its AAL3/4 does set CPI and Length. So the reference's
AAL5 performs no length check and no CRC check. We write all five and check the length, because
without a length check there is no way to notice a lost cell at all, and noticing lost cells is
the whole reason to simulate a congested ATM cloud. This is a deliberate improvement on the
reference, and it is listed as such in the open items.

Loss detection uses the genuine AAL5 length check and nothing else — no hidden sequence number,
no cell counter:

```
8 + length <= 48 * cells_received < 8 + length + 48
```

Losing any number of cells shifts the run out of that 48-octet window. The consequence is the
real one: losing the AUU cell of a PDU destroys the following PDU as well, because the two runs
merge. A test asserts exactly that, including the five-cell merged run it produces. Losing the
only cell of a one-cell PDU costs nothing else.

An SDU over `kAal5MaxSduOctets` = 65535 octets cannot be carried at all, the Length field being
16 bits wide, so the AAL drops it. It is **counted** - `sdus_oversized()` - because the first
version of this module returned without counting anything, and a jumbo datagram that disappears
with no counter is how a scenario comes to show throughput that quietly went missing. A test
pins the ceiling from both sides: 65536 octets is dropped and counted three times over, 65535 is
carried in 1366 cells.

### 4.3 The CRC

`crc32.hpp` is the reflected table CRC-32 with polynomial 0xEDB88320, table built at compile
time, checked against the published value 0xCBF43926 for the nine ASCII characters `123456789`.

The CRC is computed over `sdu_bytes || zeros(pad) || UU || CPI || length_hi || length_lo`, and
only when the SDU actually serialises — that is, when `Packet::to_bytes()` succeeds. A packet
whose size is abstract has no bytes to sum, so the field stays zero and `aal5_crc_ok` returns
`nullopt` rather than a false verdict. Both cases are tested: a real-octet SDU whose payload is
corrupted comes back `CrcError`, and an abstract SDU carries no CRC and no claim about one.

### 4.4 The reassembly timer

There **is** a reassembly timer, and it is **600 seconds** (F8): the reference creates its
reassembly buffer with a timed flush and auto-flush at 600.0. That is three orders of magnitude
longer than any sensible cell transfer delay, so in practice it never fires in a shipped
scenario; it is a last-resort garbage collector, not a protocol timer. We reproduce the value as
the default and make it configurable. The partial run is discarded *before* the new cell joins
it, so a cell arriving after a long idle period starts a fresh PDU rather than being absorbed
into a stale one.

It is an **idle check, not a scheduled timer**, and the difference is worth stating: the
reference arms a real timer and the buffer is emptied 600 seconds after its last activity whether
or not another cell ever arrives, while here the stale run is noticed by the next cell on that
connection. A connection that goes silent with a partial PDU therefore keeps those cells to the
end of the run and never increments `timeouts()`, and one whose next cell comes at T+900 records
the timeout at T+900 rather than at T+600. Nothing delivered or dropped changes - a partial run
is discarded either way and its cells were never going anywhere - but the timeout counter
under-reports, and so does any reading of how much the reassembler is holding. Arming a real
self-interrupt per connection would fix it and was left out of this branch. Open item 26.

## 5. Switching

`ConnTable` holds VP and VC cross-connects in two maps over an insertion-ordered vector, so
iteration is deterministic. A VC entry wins over a VP entry on the same port and VPI.

Translation (F11):

* **VC switching** rewrites both VPI and VCI.
* **VP switching** rewrites only the VPI and passes every VCI inside the path untouched.

In both cases `input_port`, `input_vpi` and `input_vci` are recorded before the overwrite.

**A cell on a VC the switch does not know is destroyed, and the loss is charged to no service
class** (F3). This is the fact most worth stating plainly, because it looks like a bug: the
reference deliberately does not update any cell-loss-ratio statistic for such a cell, on the
grounds that it cannot know which class the cell would have belonged to. A cell on a connection
that has been released is dropped by a separate path with a separate counter. Both are tested,
including the assertion that every class's offered and discarded counts stay at zero.

Lookup delay is configurable per switch as `vc_lookup` and `vp_lookup`, the VP lookup being the
cheaper of the two (F16). A lookup that fails is charged the VC lookup, because that is the
lookup that was performed.

**And it is charged as a delay, not only reported.** The reference hands a looked-up cell on to
its switching module with exactly that delay, so `atm_switch` holds the cell for it before it can
reach an output queue: a new forced state `lookup`, one self interrupt per cell, drained
first-in-first-out, and the held time is part of the latency the switch reports for that cell.
With both delays at their default of zero no extra event is created and the cell is handled on
arrival. A review of the first version of this module found the two attributes parsed, stored and
reported by `lookup_delay()` but never charged to anything, so a switch configured with a 6 µs VC
lookup added exactly nothing to the cell transfer delay; the end-to-end test now measures the
difference between two runs of the same scenario and requires it to be the delay, once per hop.

## 6. Policing

### 6.1 The buckets

GCRA as the reference computes it (F9):

* PCR bucket: increment `T = 1/PCR`, limit `CDVT`.
* SCR bucket: increment `1/SCR`, limit `BT = (MBS - 1) * (1/SCR - 1/PCR)`.

Note the second one: the reference's SCR limit is **BT alone**, where ATM Forum TM 4.0 writes
`BT + CDVT`. We reproduce the reference's form and make the other available, because the
difference is a real one — at MBS 5 and PCR 1000 the reference's limit is 0.081 s and TM 4.0's
is 0.082 s, and a source sitting exactly on the edge is treated differently by the two. `BT` is
clamped at zero so that an SCR above the PCR cannot produce a negative limit.

A CLP=0 cell advances both the CLP=0 bucket and the aggregate bucket; a CLP=1 cell advances only
the aggregate.

**How it advances both is the part that is easy to get wrong.** The conformance decision for a
CLP=0 cell is taken against the CLP=0 bucket *alone*, and then both buckets are set to
`max(X_1, 0) + their own increment` with `LCT = t`, using that one `X_1`. The aggregate bucket is
not tested and does not derive an `X_1` of its own, so an aggregate bucket that would itself have
called the cell non-conforming is still advanced and its last-conformance time still moves. The
first version of this module tested and committed each bucket separately, which is the same thing
only while PCR0 equals PCR; a review found it, and a CBR0 trace with PCR0 ten times the PCR now
pins the difference (the cell the reference discards was being accepted).

### 6.2 The schemes

Nine UPC schemes (F10), with four parameter sets — rt-VBR and nrt-VBR share one — and three
actions per bucket (`None`, `Tag`, `Discard`). Tagging sets CLP to 1 and forwards the cell; it
is not loss, and a test asserts that the class's cell loss ratio stays at zero while six of ten
cells are tagged. The configuration switch has the reference's five values, where `Default`
means on at a UNI and off for a PVC.

### 6.3 The strict comparison, measured

The reference's conformance test is

```
X_1 = X - (t - LCT)
if      (X_1 < 0.0)    conforming, X = Increment,       LCT = t
else if (X_1 < Limit)  conforming, X = X_1 + Increment, LCT = t
else                   non-conforming, state unchanged
```

The second comparison is **strict**. The standard's test is `non-conforming iff X_1 > L`, which
accepts the boundary. The difference is not academic, and these numbers were produced by
computing the traces rather than predicting them:

* A source paced at **exactly** the PCR with CDVT = 0 has `X_1 == 0` at every cell, so the
  reference rejects **every second cell**: the trace is `ADADADAD` where the standard's test
  gives `AAAAAAAA`.
* A cell arriving at the very instant the bucket was armed, with CDVT = 0, is rejected.
* At twice the contract rate with CDVT = 0 the pattern is period-3 — accept, reject, reject —
  so the policer passes about two thirds of the PCR, not the PCR.
* With MBS = 5 and arrivals paced at exactly the PCR, `X_1` lands exactly on the SCR limit at
  cell MBS-1, so the reference admits one conforming cell fewer than TM 4.0's MBS.

`LeakyBucket` and `Policer` therefore take an `inclusive_limit` flag, defaulting to `false`
(the reference's behaviour). One test section pins the difference deliberately; every other
policing test keeps a margin well clear of the limit, because a test that sits on a knife edge
measures the knife, not the model.

This also explains why the knife edge never bites in a shipped scenario: the reference's IP
interface defaults its CDV tolerance to **1.0 second** (F18), which is enormous compared with
any cell time.

## 7. Queueing

One queue per VC on each port. `dequeue` walks the five categories in the fixed order of
`ServiceCategory` — CBR, rt-VBR, nrt-VBR, ABR, UBR — and round-robins within a category, or
weighted round-robins when the port is configured for it. The reference's switch accepts only
round robin and weighted round robin and errors out on anything else (F12). **F12 is wrong --
corrected 2026-12-18**: the fatal-error function `ams_atm_sw_port_buffer_priority_error` is inside
`#if 0 ... #endif` in `ams_atm_sw_v3.pr.c:958-976`, its prototype is commented out at line 192 and
it has no live caller, so Priority Queuing is a supported scheme. The reference's own *default* is
round robin (`ams_tm_support.ex.c:448`), overridden by the port's `Queuing Scheme` attribute, and
a priority ordering is built only under PQ and is by configured Weight, not by service category.
Our strict priority between service categories is therefore not what the reference does by
default; this is an open finding, and open item 31's premise rests on F12 and falls with it.

Strict priority between categories is what gives a CBR VC a bounded cell delay variation while
UBR absorbs the slack. Measured, in the end-to-end test: with a 4 Mbit/s egress port (9434
cells/s), a 1000 cell/s CBR flow and a 16000 cell/s UBR flow sharing it for one second,

* the CBR class loses **nothing** — cell loss ratio exactly 0 — while the UBR class loses more
  than 30% of its cells;
* the worst CBR cell delay is **412 µs**, against a floor of 309 µs: one cell already in the
  server plus the other cell of the CBR PDU, and not a cell more;
* the worst UBR cell delay is **237 ms**, 575 times the CBR worst case — about what a 2000-cell
  buffer draining at 106 µs a cell should cost, 212 ms, plus the wait on the host's own line;
* the CBR delay deviation is under two cell times; the UBR deviation is more than fifty times
  larger.

A unit test makes the same claim without a simulation: over 300 service slots with a greedy UBR
source filling the queue, the number of CBR cells that waited more than one slot is **zero**.

Discard: four thresholds (CLP0/CLP1 × EPD/PPD) as the reference has them (F13), but **not in the
same units and not against the same occupancy**, which matters before anyone compares a loss
figure. Ours are fractions of the port's whole cell capacity and a cell is discarded when the
occupancy is at or above the threshold; the reference's are absolute cell counts compared
*strictly greater than* against the occupancy of **that VC's own queue**. On a port carrying one
VC the two differ only on the knife edge; on a port carrying ten, the reference lets each VC fill
its own queue to the threshold while ours gives up as soon as the port as a whole is that full.
See open item 22. Early packet
discard activates only at the first cell of a PDU and then discards every cell of it including
the AUU cell; partial packet discard keeps the AUU cell so the receiver still sees where the PDU
ended. Both states, and the "a PDU is in progress" flag, clear together on the AUU cell —
getting that wrong turns one congested instant into a permanently broken VC, which is exactly
the bug the tests caught. A management cell (OAM, RM) is never marked, never subject to a
threshold and never touches the PDU state; only a full buffer stops it.

EFCI is set on the way in, where the queue the cell will wait in is known.

## 8. The process models

### 8.1 `atm_switch`

States `init` (forced), `idle`, `arrival` (forced), `lookup` (forced), `transmit` (forced).
`init` reads the `SwitchSetup` installed for this module, adds the ports and cross-connects, and
registers the per-port and per-class statistics with their dimensions and annotations. `lookup`
is where a cell waits out its VP/VC lookup delay when the switch has one configured.

Each port is a server. When it is idle and the queue is not empty it takes one cell, holds it for
one cell time (424 bits over the port rate), and hands it to the link when the last bit has
gone. So a hop costs one cell serialisation plus the link's propagation delay, plus the switch's
lookup delay when it is configured. Measured over a three-switch PVC at OC-3 with 100 µs links
and no lookup delay: the minimum cell delay is 410.905 µs, which is 4 × 100 µs + 4 × 2.726 µs,
and the maximum is exactly one more cell time, the second cell of each two-cell PDU waiting
behind the first. Measured again over the same three switches with `vc_lookup` at 6 µs: the floor
is 428.905 µs, exactly 18 µs more, which is the delay once per hop and nothing else.

`arrive` does, in order: bounds and format check; count received, 424 bits; resolve the
connection (unknown or released → drop, no CLR change); count the cell as offered to its class;
police it if it is a user cell; translate; and then either hand it up, if the connection
terminates here, or enqueue it on the output port.

### 8.2 `atm_uni`

States `init`, `idle`, `segment`, `reassemble`, `transmit`. Downwards it builds the CPCS-PDU,
segments it and queues the cells; upwards it measures the cell transfer delay from the cell's
creation time, finds the reassembly context for the VC, and on delivery measures the AAL5 delay
from the SDU's creation time and sends the SDU up.

**The host does not police its own output.** UPC belongs to the network side of the UNI. A host
that policed itself would make a non-conforming source impossible to simulate.

### 8.3 Setup installation

Both models read a setup structure installed before the run and read-only during it, kept in a
registry keyed by `(network, module)` so two networks in one process cannot collide.
`clear_atm_setups()` empties it. This is the same house pattern the `mpls` module uses.

## 9. Statistics

Every name below was read off the reference install. They are reproduced exactly, because a
results comparison against the reference is impossible otherwise.

### 9.1 Per cell, at the AAL (F4, F15)

`ATM.Cell Delay (sec)`, `ATM.Cell Delay Variation`, `ATM.AAL5 Delay (sec)`,
`ATM.AAL5 Delay Variation`.

**A delay-variation series is the VARIANCE of the delay samples so far, in seconds squared — not
their standard deviation.** The reference's own helper computes `sum(x^2)/n - mean^2`, clamps a
rounding-negative result to zero and writes exactly that; nothing takes a square root of it. The
names corroborate it: every delay name ends in `(sec)` and no variation name carries a unit at
all. The first version of this module took the square root, which made every `… Delay Variation`
series wrong by orders of magnitude — at a 2.2 µs spread, 2.2e-6 instead of 4.9e-12. A test now
recomputes the variance from the samples and separately requires the written value *not* to be
the deviation.

Each of these four names is registered **twice**, once local and once global, and both handles
get the same sample on every cell, because that is what the reference does
(`ete_delay_global_shandle` and `ete_delay_local_shandle` are both written, and so are the
per-class pair). The first version registered only the local ones, so the global series did not
exist at all.

Two accumulation differences remain and are not fixed here: the reference accumulates its delay
samples **per call** — the variance a cell's sample carries is the variance of its own
connection's delays — while ours accumulates per terminating host (and per class for the
per-class names); and its global counters are process-wide rather than per node. Open item 20.

### 9.2 Per service class (F4)

Indexed in the order CBR, RT_VBR, NRT_VBR, ABR, UBR: `ATM.<TAG> Cell Delay (sec)`,
`ATM.<TAG> Cell Delay Variation`, `ATM.<TAG> Cell Loss Ratio`.

### 9.3 Per switch port (F14)

`ATM Switch.Cell Latency (secs)` — note "secs", not "sec" —
`ATM Switch.Traffic Sent (packets/sec)`, `... Sent (bits/sec)`, `... Received (packets/sec)`,
`... Received (bits/sec)`, `... Dropped (packets/sec)`, `... Dropped (bits/sec)`,
`ATM Switch.Buffer Usage (packets)`, `... (bytes)`, `ATM Switch.Queuing Delay (sec)`,
`ATM Switch.Queue Delay Deviation (sec)`.

The names are the reference's, letter for letter. The **dimension** is not, and the title of this
section overstates what was reproduced:

* In the reference the ten statistics other than `Cell Latency` are registered per **queue** —
  the dimension string names the port, the buffer pool and the queue index — so a port with ten
  per-VC queues has ten instances of each. Ours are registered per **port**, with the port as the
  dimension and an annotation of our own. A reader looking for one queue's buffer occupancy will
  not find it.
* `Traffic Sent`, `Traffic Received`, `Traffic Dropped` and `Cell Latency` also exist in the
  reference as *undimensioned* whole-device statistics of its ATM **cloud** node (registered at
  index 0), which is a different device from a switch with ports. Ours at index 0 is port 0 only.
* `Cell Latency (secs)` is not even the same quantity: in the reference it is a latency *drawn
  from a configured distribution* and then stretched to keep the port FIFO — an input. Ours is a
  measurement, from the cell's arrival on an input port to its last bit leaving an output port.
  A comparison of the two series is meaningless whatever the name says.

One thing in this group is deliberately **not** the variance: `Queue Delay Deviation (sec)` is a
standard deviation, because its name carries the unit `(sec)` and a variance of a delay is not in
seconds. The reference hands this series to its shared queue-manager library under a "queuing
delay jitter" selector. **That library is NOT a header and a binary** -- corrected 2026-12-18:
`~/opnet_std/std/utilities/oms/oms_qm.ex.c` is 185 KB of source and "jitter" appears in it, so
what it computes can be read and this is an open finding rather than an unknown. The name was
followed instead of guessing, which may still turn out to be right. The AAL's `Delay
Variation` names, which carry no unit, are the variance - see 9.1.

Open item 21.

### 9.4 Per VC

Group `ATM VC`: `Load (bits)`, `Load (bits/sec)`, `Load (cells)`, `Load (cells/sec)`,
`Throughput (bits)`, `Throughput (bits/sec)`, `Throughput (cells)`, `Throughput (cells/sec)`,
`Utilization`, each dimensioned per VC and annotated.

The annotation **text** is ours. The reference builds its annotation from a format string naming
the connection, its VPI, its VCI and its call number; we use the same four facts with our own
punctuation, because a format string is expression rather than fact. A scenario that matches
annotations verbatim against the reference will not match.

### 9.5 Cell loss ratio (F17)

```
CLR = cells discarded / cells offered
```

Discarded over **offered**, not over offered plus delivered. That shape is the reference's and a
cell on an unknown VC is counted in neither term (F3, F17).

**The denominator is not the reference's, and the earlier claim here that it was is withdrawn.**
The reference increments its "cells sent" counter **once per cell**, in the ATM layer of the node
that *injects* the cell into the network, into counters that are global to the whole simulation;
every switch then divides its own discard count by that network-wide total. Ours calls `offered()`
in each switch the cell crosses, into counters that belong to that switch. Consequences:

* over an N-switch path our denominator is N times the reference's, so our ratio is about N times
  smaller for the same losses. The three-switch end-to-end scenario is exactly that case.
* signalling and control-channel cells are excluded from both of the reference's counters and
  from neither of ours.

Reproducing it needs a counter shared by every node in the network and mutated during the run,
which this tree forbids: a shared mutable accumulator would make the written series depend on the
order in which partitions reach it, and the determinism rule is not negotiable for a statistic.
What is written here is therefore a **per-switch** cell loss ratio under the reference's name.
Open item 19.

## 10. The builder

`AtmBuilder` builds switches, hosts, links, cross-connects, host connections, terminations and
whole PVCs on a `process::Network`. `attach_host` puts an AAL5 entity on a node that already
exists, which is how an IP stack ends up over ATM.

`add_pvc` builds one direction only, and says so in its own comment. A bidirectional PVC built
behind the caller's back is exactly the kind of thing that makes a loss figure wrong, so a
scenario that wants two-way traffic calls it twice.

## 11. IP over ATM

**Which flavour the reference uses, since the task asked.** It is neither pure RFC 2225/1577
classical IP with ATMARP nor only LANE. The reference's IP interface adapts straight onto AAL5
and resolves the next hop to a configured PVC, SVC or PVX with a per-connection traffic
contract; there is no ATMARP packet format anywhere in it, and its ATM address resolution is an
*example* model reading a static text table of (network number, node number) → physical address.
LANE exists as a separate suite, and the reference's IP interface source does include the LANE
header (F18).

So that is what this module does: `atm_uni` reads the next hop IP has already written into the
datagram and maps it to a VC through a static table. With a strict mapping an SDU whose next hop
no VC serves is dropped and counted; without one, the single PVC of a point-to-point link is
used, because on such a link there is nothing to resolve. A silent send on the wrong VC is never
an option.

The test for this uses the `ip` module and its own test harness unchanged. Measured: a
1000-octet payload becomes a 1020-octet datagram, 22 cells, and arrives whole after
23 × 2.726 µs + 2 × 50 µs. At an MTU of 576 the same payload is fragmented by IP into datagrams
of 572 and 468 octets, which cost 13 and 10 cells — **23 cells rather than 22**, because each
fragment is its own CPCS-PDU. Charging the unfragmented figure is an easy way to under-count the
load on an ATM link.

A second test puts the real `udp` module on top of the real `ip` module, so the whole stack
runs with nothing stubbed between the application and the cells:

```
application -> tpal -> udp -> ip_encap -> ip -> aal5 -> switch -> aal5 -> ip -> ... -> application
```

Both modules are used exactly as their own modules ship them — the UDP module's own application
stub, its `tpal_v3`, the IP module's `ip_encap_v4` and `ip_dispatch` — and ATM appears to IP as
an interface whose lower layer is ATM. Measured: 1000 octets of application data plus the
8-octet UDP header and the 20-octet IP header is a 1028-octet datagram, which with the 8-octet
CPCS-PDU trailer is 1036 octets, padded to 1056 — **22 cells**, and the AAL agrees with the hand
computation. The application packet arrives whole; the switch translated 1/100 to 2/200 and
charged 424 bits a cell on both sides; and `UDP.Session Delay (sec)`, which UDP measures TPAL to
TPAL without knowing ATM exists, is 23 × 2.726 µs + 2 × 50 µs to within 5 ns — the ATM path and
nothing else, because UDP, TPAL and IP all use forced, zero-time sends here.

The one piece of scaffolding that is not shipped by another module is the node model: the
creation order of the modules inside a host is part of it, and it is not the order of the layers
(`udp` has to exist before `ip_encap` and before the application, for the reasons the UDP
module's own validation case records).

The reference's IP interface defaults, for the record: PCR 1000000/384, CDVT 1.0 s, SCR
0.5×1000000/384, MBS 10, MCR 0, CDV 10, CTD 200, CLR 3e-07.

## 12. The scenario file

One directive a line; `#` to end of line is a comment; a line ending in `\` continues.

```
seed N | partitions N | threads N | duration SECONDS
switch NAME ports=N [rate=] [buffer=] [scheme=rr|wrr]
                    [epd0=] [epd1=] [ppd0=] [ppd1=] [efci=] [vc_lookup=] [vp_lookup=]
host NAME [rate=] [buffer=] [reassembly_timeout=] [strict_mapping=yes|no]
link A:PORT B:PORT [delay=]
vc NAME host=NAME vpi=V vci=V [category=] [pcr= pcr0= scr= scr0= mcr= mbs= mbs0= cdvt=]
                   [weight=] [next_hop=A.B.C.D] [default=yes|no]
xc SWITCH in=PORT/VPI/VCI out=PORT/VPI/VCI [category=] [contract] [weight=] [vp=yes|no]
term HOST vpi=V vci=V [category=]
source HOST vc=NAME interarrival=T size=BITS [start=] [stop=]
sink HOST
```

A category is `cbr`, `rtvbr`, `nrtvbr`, `abr` or `ubr`. A time is a bare number of seconds or
one with the suffix `s`, `ms`, `us`, `ns` or `ps`; a rate may be written `155.52e6` or
`155.52M`. Every directive maps onto exactly one builder call: there is no routing, no path
finding and no implied reverse direction.

Nothing is guessed. An unknown directive, an unknown key, a key given twice, an unknown name, a
port out of range, a duplicate VPI/VCI, a bad value or a missing required key is an error naming
the line it is on. Fifty-five of those messages are pinned by a test together with the line
number they report, and a fifty-sixth in the continuation test, which checks that a continued
directive reports the line it began on rather than the line it ended on. A negative value, an
infinity and a NaN are refused everywhere a number is read, because each of them would reach a
narrowing cast or `SimTime::from_seconds` as undefined behaviour rather than as a wrong answer;
only a source's `stop` may be negative, where -1 is the source model's "Infinity".

**And so is a finite value too large for where it is going**, which the first version of the
parser was not: a finite double narrowed to an out-of-range integer is exactly the same undefined
behaviour. `switch a ports=1e20` parsed, was cast, and then sent the switch off to build whatever
number fell out of that cast — measured at 21 TB of address space and 11 GB resident before the
test binary was killed. Every key with an integer destination is now range-checked against that
destination's width before the cast; a time is bounded at **86400 seconds** of simulated time
(`SimTime` itself runs out near 106 days, so this leaves room to spare); a switch is bounded at
**1024 ports**, far more than the largest ATM device in the reference's library has; and
`partitions` and `threads` are bounded the same way. Twelve of those refusals are pinned with
their line numbers, together with a check that a day of simulated time and a 1024-port switch
still parse, so the bounds cannot quietly tighten.

A scenario in this form was checked against the equivalent C++: the same 503 PDUs, 1006 cells and
zero loss, and bit-identical results under one, two and four partitions crossed with one and four
threads. Nodes go round the partitions in declaration order, and the test checks that they really
did land in three different partitions rather than assuming it — so every link in a partitioned
scenario needs a positive delay, or the conservative kernel has no lookahead to work with.

## 13. Determinism

The ATM module makes **no random draws at all**. Two tests pin this:

* The three-flow, three-switch scenario — one CBR, one UBR and one nrt-VBR flow with a policed
  contract, a loaded 8 Mbit/s port, cells lost in switch queues, cells discarded and cells
  tagged by policers — produces a byte-identical signature under 1, 2 and 4 partitions crossed
  with 1 and 4 threads. The signature is not a set of totals: it is every statistic sample, with
  its time in picoseconds and its value in hexadecimal float, plus every per-port counter and
  every class's cell loss ratio, and it is over 100 kB long.
* The same scenario under two different seeds gives the same signature, which is what rules out
  a hidden source of randomness rather than merely a well-behaved one.

The partition assignment is a pure function of a node's place in the topology, so adding
partitions never changes which node is which.

### 13.1 What the determinism review added, and why the earlier evidence was weaker than it looked

Three things were wrong with the evidence above, and all three are fixed in
`tests/test_determinism.cpp`.

**The signature did not contain the switch statistics.** The eleven `ATM Switch.*` series were in
no comparison at all, and only the LAST switch's cell loss ratios survived (`r.clr[c]` was
assigned, not accumulated, inside the loop over switches), so a difference in any earlier switch
was invisible. `ScenarioResult::full_signature()` now carries every statistic series of every
switch and every host by name and dimension index, every global series, the per-VC counters of
every port, the per-switch ratios, and `events_executed` — which is a property of the model and
must not move with the partitioning.

**The threads were barely doing anything at the same time.** `process::NetworkConfig` leaves
`end_lookahead` at 0, which the process module hands the kernel as `max_run_ahead = 0`:
partitions then execute only *simultaneous* events concurrently. Measured on four switches and
four flows in a release build, a 1-second run is **one** window at one partition and **446 001**
windows at two or more — one barrier per distinct event time. A "bit-identical under 4 threads"
result obtained that way says much less than it sounds. The new test repeats the whole comparison
with a positive run-ahead of 1, 50 and 100 µs (the links are 100 µs, so this is still inside the
conservative bound) and asserts the windows really did widen; at 100 µs they fall from 446 001 to
8 001 and the peak outbox rises from 1 to 37, so the partitions really are overlapping.

**No configuration was ever run twice.** A cached value that survives a run, or a static registry
that is not fully reset, shows up only when one configuration is run again after others have been
run in between. It is now.

Measured results, all of them identical:

| Comparison | Combinations | Verdict |
|---|---|---|
| horizon 0.4 s, partitions 1/2/4/8 x threads 1/2/4/8 | 16 | every statistic identical |
| horizon 0.2 s, run-ahead 1/50/100 µs x partitions 2/4/8 x threads 1/4/8 | 27 | every statistic identical |
| horizon 0.2 s with a 5 µs VC and 2 µs VP lookup delay, partitions 2/4/8 x threads 1/4 | 6 | every statistic identical |
| 8 switches, run-ahead 100 µs, 5/2 µs lookups, partitions 1/2/4/8 at 8 threads | 4 | every statistic identical |
| the same configuration again after three others | 1 | identical |
| seeds 1 and 123 456 789 | 1 | identical (the module draws no random numbers) |
| `events_executed` across all of the above | — | 852 022 in every single run |

The two full sweeps (16 and 27 combinations) were run once during the review and are not what is
committed: they cost about five minutes under AddressSanitizer, which is too much for a gate that
runs on every build. The committed test walks the corners of each grid at a shorter horizon, and
the module's suite grows from 78 s to about 200 s under GCC with ASan and UBSan as a result. The
eight-switch sweep is committed but hidden behind the `[.wide]` tag, like the cost tests, so it
runs on request and not on every build: `netlab_atm_tests "[.wide]"`, 17 assertions, passing.

Five things were looked for specifically. Four were not found: an `unordered_map` or
`unordered_set` anywhere in the module (there is none; every associative container is `std::map`
and every one of them is used through `find`, never iterated into a decision); a random draw of
any kind (none, in any file of the module); a wall-clock read, a `getenv` or a `thread_local`
outside the hidden cost tests (none); and an event scheduled across a partition boundary with
less delay than the declared lookahead (every cross-module send goes through a stream whose delay
*is* the lookahead, and every self interrupt stays inside one module - including the new
lookup-done interrupt). There is also no floating-point sum that crosses a partition: the only
running totals in the module are a port's delay sum and sum of squares, which belong to one
module and therefore to one partition, and the per-class loss counters, which are integers
divided at the moment the statistic is written.

The fifth was found, and it turned out to be two defects in the same place: the process-global
setup registries.

*A recycled address.* The registries were keyed by `(const process::Network*, ObjId)`, and only
`Scenario`'s destructor clears them, so a network built with `AtmBuilder` and then destroyed left
its entries behind for whatever network was built at the same address next. The test that shows
it placement-news two networks into one buffer, so the address really is reused rather than
probably reused: with the old key the second network's switch came up holding the dead one's four
ports. The key is now an epoch stamped into the network's own simulation attributes, which dies
with the network, so there is no ordering by address left in the module at all.

*A freed configuration.* A process takes a view of its setup when it initialises and dereferences
it on every cell for the rest of the run, and the registry handed out a pointer into a map node.
`clear_atm_setups()` - which every test in this module calls before it builds - destroyed that
node under any network that was still running. The suite never tripped it only because
`run_scenario` builds and runs inside one function. With the old code the new test gets

```
ERROR: AddressSanitizer: heap-use-after-free
SUMMARY: ... src/proc_uni.cpp:161 in netlab::atm::AtmUniProcess::transmit_enter()
```

The registry now stores shared pointers and hands one out, so a running process owns its
configuration for as long as it needs it.

## 14. Measured numbers in this document, and what measured them

Every figure above came from a test in `sim/modules/atm/tests/`, built with GCC 15 and Clang at
`-O0` with ASan and UBSan on, and the whole module is 100 test cases and 3782 assertions -
the builder's, plus both reviews' own suites, measured on the merged tree:

| Figure | Where |
|---|---|
| padding table, length-check invariants, loss scenarios | `test_aal5.cpp` |
| 0.081 vs 0.082 burst tolerance, `ADADADAD`, period-3 trace, MBS edge | `test_gcra.cpp` |
| 0 CBR waits over one slot in 300 slots | `test_queueing.cpp` |
| 410.905 µs floor over three switches, 428.905 µs with a 6 µs VC lookup | `test_endtoend.cpp` |
| the smallest and largest SDU, a zero-length run, a port with no rate, a switch with no ports, the parser's value bounds, a next hop on an ICI | `test_edges.cpp` |
| CBR worst 412 µs, UBR worst 237 ms, CLR 0 vs > 0.3 | `test_endtoend.cpp` |
| 100 kB signature identical over 6 partition/thread combinations | `test_endtoend.cpp` |
| 22 cells for a 1020-octet datagram, 23 when fragmented | `test_ipoveratm.cpp` |
| 22 cells for a 1028-octet UDP/IP datagram, `UDP.Session Delay (sec)` to 5 ns | `test_udpoveratm.cpp` |
| 503 PDUs / 1006 cells from the text scenario | `test_scenario.cpp` |

The whole tree, not only this module, was built and run under both compilers at this commit.
GCC 15: `100% tests passed, 0 tests failed out of 30`, 1962.69 s. Clang 21.1.8:
`100% tests passed, 0 tests failed out of 30`, 1618.57 s. Re-measured on the review branch in two
fresh build trees of its own, after the fixes above: GCC 15
`100% tests passed, 0 tests failed out of 30`, 1981.71 s; Clang 21.1.8 the same verdict,
1569.61 s; and `netlab_atm_tests` alone, through ctest on the final code, 97.30 s. Both builds are warning-free under
`-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror` with ASan and UBSan on. The per-test
wall-clock limit was raised from ctest's default 1500 s to 4000 s for those two runs, because
the machine was carrying a load average near 50 from other work; that limit is a stopwatch, not
an assertion, and nothing a test checks was changed.

**ThreadSanitizer: clean.** `netlab_atm_tests` was built in a separate tree with
`-DNETLAB_SANITIZE=OFF -DNETLAB_TSAN=ON` (ASan and TSAN cannot share a binary) and run whole:
`All tests passed (3643 assertions in 89 test cases)`, exit 0, and **zero** `WARNING:
ThreadSanitizer` lines in the output. That build was itself warning-free. The determinism tests
in the suite run the four-thread, four-partition path, so the race check has real threads to look
at and not only single-threaded code. This closes open item 18, which the first version of this
document left open.

### 14.1 Cost, measured

Measured by `tests/test_cost.cpp`, which is hidden behind the `[.cost]` tag so that no gate ever
depends on a wall-clock reading. Run it with `netlab_atm_tests "[.cost]"`. The figures below come
from a build configured `-DNETLAB_SANITIZE=OFF -DCMAKE_BUILD_TYPE=Release`, because the default
build is `-O0` with ASan and UBSan and its timings say more about the sanitizer than about the
model. **The machine is shared and was carrying a load average between 12 and 17 while these were
taken**, so treat the absolute times as a floor and the ratios as the result. The whole set was
re-measured at the final review commit with the machine near a load average of 15: every event
count was identical to the digit (87 007, 129 008, 213 010, 381 014, 174 007, 348 002, 696 035,
and 852 022 for every partitioned run), every window count and peak outbox was identical, and
the rates came out between 1.34 and 1.71 million events a second — faster throughout, which
is what a quieter machine looks like and why the times below are a floor.

Throughput and how it scales. Each row is a 1-second run; the flow offers 1000 SDUs a second of
1000 octets, which is 22 cells each.

| Scenario | Events | Wall clock | Events/s | Retained RSS |
|---|---|---|---|---|
| 1 switch, 1 flow | 87 007 | 0.094 s | 926 000 | +17.3 MB |
| 2 switches, 1 flow | 129 008 | 0.142 s | 908 000 | +35.5 MB |
| 4 switches, 1 flow | 213 010 | 0.282 s | 755 000 | +63.7 MB |
| 8 switches, 1 flow | 381 014 | 0.493 s | 772 000 | +129.0 MB |
| 1 switch, 1 flow, 2x load | 174 007 | 0.112 s | 1 551 000 | +36.0 MB |
| 1 switch, 1 flow, 4x load | 348 002 | 0.230 s | 1 512 000 | +67.8 MB |
| 1 switch, 8 flows | 696 035 | 0.536 s | 1 298 000 | +150.3 MB |

Events grow linearly in cells and linearly in switches — about **two events per cell per hop** —
and nothing in the module is quadratic. The per-cell cost against the number of VCs sharing one
output port, at constant total offered load, is 1 047 000 events/s at 4 VCs and 630 000 at 128,
so the round-robin scan over a category's VCs costs **1.7x for 32x the VCs**, not 32x: it is
short-circuited by the port's own occupancy check.

Memory is the real limit, and it is the statistics. The module writes **24.4 statistic samples
per cell** — 513 004 samples for 21 000 cells and 2 051 979 for 84 000, the same ratio at both
sizes — and `op_stat_write` keeps every sample for the whole run, so **670 to 760 bytes a cell**
(13 676 KiB and 62 228 KiB of resident memory for those two runs) is retained and never released,
linear in cells x switches and in the length of the run. Open item 20 breaks the 24.4 down.

The topology itself costs too little to measure this way. Twenty networks of 2 switches, twenty
of 32, and twenty with 1 010 cross-connects each all moved resident memory by less than
`/proc/self/statm`'s page granularity, in the first measurement and again at the final commit. An
earlier run of the same test reported about 3.4 kB a switch module; that was allocator noise, and
the honest statement is that neither a switch module nor a cross-connect is measurable against
this method. A figure for either needs an allocator hook, not RSS.

Partitioning costs time rather than saving it, and open item 21 says why. Four switches, four
flows, 84 000 cells, same release build, `events_executed` identical at 852 022 in every row:

| Partitions | Threads | Run-ahead | Windows | Wall clock |
|---|---|---|---|---|
| 1 | 1 | — | 1 | **0.84 s** |
| 2 | 1 | 0 | 446 001 | 0.77 s |
| 2 | 4 | 0 | 446 001 | 2.10 s |
| 4 | 4 | 0 | 446 001 | 2.81 s |
| 8 | 1 | 0 | 446 001 | 1.60 s |
| 8 | 2 | 0 | 446 001 | 2.57 s |
| 8 | 4 | 0 | 446 001 | 3.32 s |
| 8 | 8 | 0 | 446 001 | **9.05 s** |
| 8 | 1 | 10 µs | 65 001 | 1.21 s |
| 8 | 8 | 10 µs | 65 001 | 2.00 s |
| 8 | 1 | 100 µs | 8 001 | 0.87 s |
| 8 | 8 | 100 µs | 8 001 | 1.41 s |

### 14.2 Sanitizers, at the review commit

The whole tree was rebuilt from scratch in three configurations, with `cmake` 4.2.3, `g++` 15.2.0
and `clang++` 21.1.8, and the full `ctest` suite was run in each. All three are clean under
`-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror`.

| Configuration | Result | `netlab_atm_tests` | Whole suite |
|---|---|---|---|
| GCC + ASan/UBSan | **30 of 30 passed, 0 failed** | 236 s | 1 575 s |
| Clang + ASan/UBSan | **30 of 30 passed, 0 failed** | 128 s | 1 343 s |
| GCC + ThreadSanitizer (`-DNETLAB_SANITIZE=OFF -DNETLAB_TSAN=ON`) | **29 of 29 passed, 0 failed, no data race reported anywhere** | 237 s | 1 755 s |

The ThreadSanitizer run excludes one test, `netlab_validate_case_eth_coax_collisions`, and the
reason is cost rather than a failure: that ethernet validation gate takes 768 s unsanitized and
1 575 s under ASan, and under ThreadSanitizer on a machine carrying a load average above 20 it
ran past the 9 000 s limit the first attempt allowed it. No ATM code is on its path. In every
other test, this module's included, ThreadSanitizer reported no race and no warning of any kind,
which is what closes open item 18.

`netlab_atm_tests` grew from 78 s to 236 s under GCC with ASan and UBSan, all of it the
determinism work in section 13.1. The module's suite is 85 test cases and 3 571 assertions; the
hidden `[.cost]` and `[.wide]` tests are additional and run on request. The module's own suite
was run again at the final commit of the review in all three configurations - 85 cases and 3 571
assertions passing under GCC with ASan and UBSan, under Clang with ASan and UBSan, and under
ThreadSanitizer with no race.

## 15. Confirmed against the real install

Eighteen behavioural facts were read out of the reference install read-only, and the install was
confirmed to be the real one: the byte sizes of three of its compiled process models — the AAL5
connection model, the ATM layer model and the ATM switch model — listed through the simulator's
own Windows VM, match the extracted copies exactly, at 54,110, 145,354 and 241,418 bytes. (Their
file names are the reference library's own identifiers and are deliberately not written down
here; the sizes are the fact that establishes provenance.)

A later review re-read twelve of the eighteen against the install from scratch. Ten held exactly
as written, including the 424-bit cell and its value-then-zero impulse, the AAL5 padding
arithmetic, the 600-second reassembly flush, the strict `<` in the GCRA with its SCR limit of BT
alone, the bucket pairing of all nine UPC schemes, the fatal error on a buffer scheme that is not
round-robin, the payload-type constants 0/1/9/17/33 with their masks `&1` and `&57`, the AAL5
model writing only the UU field, the statistic names, and the lookup delay being a real delay.
Two did not hold and the rows below were rewritten: F15 (a delay-variation value is the variance,
and the names are registered local *and* global) and F17 (the cell-loss denominator is counted
once per cell by the injecting node, in counters global to the simulation). Three further facts
- the dimensioning of the switch statistics, the units of the EPD/PPD thresholds, and
`Cell Latency` being a drawn rather than a measured latency - turned out to differ from what this
module does and are now open items 21 and 22. Two more were recorded as impossible to settle from the
install "because the reference computes them inside a library that ships as a header and a binary:
the queue-delay jitter and the EFCI threshold". **That was wrong, and was corrected on
2026-12-18.** `~/opnet_std/std/utilities/oms/` holds 48 `.ex.c` files, 1.9 MB of source, including
`oms_qm.ex.c` at 185 KB with the round-robin queue-select dispatch table in it; and the EFCI
threshold is not in that library at all, but in `ams_tm_support.ex.c` around line 1845, where it
is computed as `efci_thres * q_size / 100` and compared with strict `>` against that queue's
absolute cell count. Both items are settleable from source and are now open findings, not
unknowns.

| | Fact | What was found |
|---|---|---|
| F1 | cell geometry and link load | 424 bits a cell, 384 of payload; the five-octet header **is** counted in link load |
| F2 | modelling fields | the cell header carries four non-standard members and the HEC is an information element |
| F3 | a cell on an unknown VC | destroyed, status DISCARDED, and **no CLR statistic updated**, deliberately |
| F4 | statistic names | `ATM.Cell Delay (sec)`, `ATM.Cell Delay Variation`, and per-class tables in CBR, RT_VBR, NRT_VBR, ABR, UBR order |
| F5 | AAL5 padding | `(sdu+8)` rounded up to a multiple of 48, then set as the total size |
| F6 | payload type | values 9, 17, 33 masked with `&1` and `&57`; wider than the three-bit field |
| F7 | AAL5 trailer | the format has UU, CPI, Length, CRC, but AAL5 writes only UU — **no length or CRC check** |
| F8 | reassembly timer | yes: a **600-second** timed flush with auto-flush |
| F9 | GCRA | strict `<` against the limit; the SCR limit is **BT alone**, not BT + CDVT; and a conforming CLP=0 cell writes one `X_1` into both of its buckets |
| F10 | UPC | nine schemes, five configurations, three actions, four parameter sets; tagging sets CLP=1. **Re-read during review: the bucket pairing of all nine is as implemented** |
| F11 | translation | VP switching rewrites only the VPI; VC switching rewrites both |
| F12 | scheduling | ~~round robin and weighted round robin only; anything else is a fatal error~~ **WRONG, corrected 2026-12-18**: the fatal error is dead code (`#if 0`, no caller). Round robin is the *default*; Priority Queuing is supported, and orders by Weight, not service category |
| F13 | discard | four thresholds, CLP0/CLP1 × EPD/PPD, as absolute cell counts compared strictly greater-than against the **VC's own** queue occupancy; EPD takes the whole PDU, PPD keeps the AUU cell |
| F14 | switch statistics | eleven names, including `Cell Latency (secs)` with that spelling; ten of them dimensioned per **queue**, and `Cell Latency` is a drawn latency rather than a measured one |
| F15 | AAL5 statistics | `ATM.AAL5 Delay (sec)`, `ATM.AAL5 Delay Variation`; a "Delay Variation" value is the **variance**, and each name is registered both local and global |
| F16 | lookup delays | separate VC and VP lookup delays, the VP lookup cheaper, **charged as a real delay** on the way to the switching module |
| F17 | cell loss ratio | discarded over **offered**, where "offered" is counted once per cell by the node that injects it, in counters global to the whole simulation |
| F18 | IP over ATM | IP-interface-over-AAL5 with configured PVC/SVC/PVX; ATMARP is an example model with a static table; LANE is a separate suite; CDVT defaults to 1.0 s |

## 15a. The attribute interface

`FsmDef::attributes` is the list a model *declares*: the names, types, defaults, units, doc
strings and symbol maps that `process::Network` seeds onto a module at creation, that
`Network::attr_symbol` resolves display strings through, that the process editor encodes and
that the CLI lists. A model with an empty list cannot be configured from the CLI or the
interface at all.

An empty list is not automatically a gap. A reference `.pr.m` file's string table begins with
the model's *own* attributes and then the inherited module set (`begsim intrpt`, `doc file`,
`nd_module`, ... `super priority`); a model whose table starts straight at `begsim intrpt`
declares nothing of its own, and for that model an empty list here is the parity-correct answer.
Every model of this module was checked that way against the installed reference.

**The override rule.** This module already had its configuration as a C++ setup struct, and
existing scenarios and tests fill it programmatically. Declaring an attribute must not break
them, so the seam between the two obeys one rule: *an attribute whose current value differs from
the default its model declared wins over the setup struct; an attribute that is absent, or still
at its declared default, leaves the setup alone.* It is idempotent, it changes no run that does
not set an attribute, and a declared default is always the value **this port** falls back to --
never the reference's, where the two differ -- so a user who leaves a setting alone gets the
behaviour the module has always had. Where a reference default differs from the shipped one,
the attribute's own doc string says so.

`atm_switch` and `atm_uni` are this port's own split of the reference's ATM layer, so neither
has a `.pr.m` counterpart whose attribute list could be matched row for row -- which is why both
shipped with an empty list for so long. The individual leaves do exist, on the reference's ATM
layer model, and both models now publish the scalars of their setup struct:

* `atm_switch`: `VP Lookup Delay` and `VC Lookup Delay` (§5), and the port queue block --
  `Size`, `Queuing Scheme`, `EFCI Threshold` and the four CLP discard thresholds (§7).
* `atm_uni`: the same port queue block, plus `strict vc mapping`, `reassembly timeout`,
  `aal5 cpcs uu` and `aal5 cpi`.

Every name the reference also uses is spelled exactly as the reference spells it; the four the
reference has no counterpart for are spelled in this port's own lower-case style, as `write isis
traffic stats` and `rsvp jitter` are elsewhere. The reference's third `Queuing Scheme` setting,
`Priority Queuing`, is not declared because this port does not implement it.

What is **not** published: the tables -- ports, connections, terminations, per-connection
weights -- and the stream indices, which are module wiring rather than user configuration. A
scenario that wants one port of a switch configured differently from the rest still says so
through `SwitchSetup`; the declared port block is the default for every port, which is the
semantic the reference's own `Port Buffer Configuration` has.

Four of the shipped queue defaults differ from the reference's, and each attribute's doc string
names the reference's value: the buffer is 1000 cells rather than 10000, the EFCI threshold 80%
rather than 50%, CLP0PPD 100% rather than 87.5% and CLP1PPD 95% rather than 50%. The declared
default is the shipped one, so no existing run moves.

## 16. What is **not** implemented

Said as plainly as what is.

1. **No signalling and no SVCs.** Connections are static PVCs installed before the run. There is
   no UNI signalling, no call setup, no call teardown and no call-number statistic dimension.
   `ConnStatus::Released` exists and is honoured, so a scenario can take a connection down, but
   nothing in the module ever sets it on its own.
2. **No PNNI.** The reference has a whole PNNI suite; none of it is here.
3. **No LANE.** No LAN emulation client, server, configuration server or broadcast-and-unknown
   server, and no Ethernet-over-ATM bridging.
4. **ABR is a service category, not a feedback loop.** Cells of an ABR VC are queued and
   scheduled, and EFCI marking works, but there is no RM-cell loop: no ERICA, no explicit-rate
   feedback, no Nrm/Trm/Mrm/ADTF/CDF/TBE/ICR, no ACR adaptation, no virtual source / virtual
   destination mode, and no allowed-cell-rate statistic. The `atm_rm_cell` format is declared and
   unused. An ABR VC therefore behaves like a UBR VC with a higher scheduling priority, which is
   **not** what the reference does, and a scenario that depends on rate feedback will give the
   wrong answer. The reference also treats EFCI and ERICA as the two settings of one switch
   attribute, so a switch configured for explicit-rate feedback marks no EFCI at all, and it
   skips signalling and RM cells when marking; here EFCI marking is unconditional for a data
   cell on an ABR VC, there being no feedback-scheme attribute to turn it off.
5. **Only AAL5.** No AAL1, no AAL2, no AAL3/4. AAL3/4 is the one the reference actually fills the
   CPI and Length fields for.
6. **No compound-cell mode.** The reference can represent a whole CPCS-PDU as one packet standing
   for `total_size / 424` cells, as a speed optimisation. We always segment. Results are the
   same; run time is not.
7. **`op_sar_*` is still unimplemented in the `process` module.** The 292-name KP compatibility
   layer declares the SAR buffer family and every one of them returns "unimplemented". This
   module implements its own segmentation and reassembly in `aal5.hpp` rather than filling in the
   shared layer, specifically to keep the shared-file edit count at zero while two other agents
   work on sibling modules. A model ported onto the KP layer that calls `op_sar_buf_create` will
   still fail.
8. **No `netlab` CLI integration.** The scenario format of section 12 is parsed and run by this
   module, so a scenario needs no C++ — but it is not reachable from the `netlab` executable. The
   CLI instantiates `netmodel::ProcessBehaviour` models, whereas every protocol module in this
   tree, ATM included, is built on the `process::Process` FSM runtime. No protocol module
   registers with the CLI today, and bridging the two runtimes is shared infrastructure rather
   than an ATM feature. `netlab info` therefore does not list an ATM node or link type.
9. **No `netmodel` node or link types.** For the same reason: an ATM switch and an ATM host are
   built by `AtmBuilder` or the scenario file on a `process::Network`, not placed in a
   `netmodel::Network`.
10. **The per-VC statistics are declared, not written.** Section 9.4's nine `ATM VC` names and the
    annotation helper exist and are tested as names; the switch and the host do not yet write
    per-VC load, throughput and utilisation samples. The per-port and per-class statistics are
    written.
11. **The per-VC annotation text differs from the reference's.** Deliberately, for clean-room
    reasons; see section 9.4. Automatic comparison of annotation strings will not match.
12. **No OAM processing.** OAM cells are carried, queued and never marked or discarded by a
    threshold, which is correct, but nothing generates them, terminates them or acts on them:
    no continuity check, no loopback, no alarm indication signal, no performance monitoring.
13. **The AAL5 length and CRC checks are an improvement on the reference, not a reproduction.**
    The reference checks neither. A scenario comparing AAL5 delivery counts against the
    reference under loss will differ, and ours will be the smaller number.
14. **A cell handed up by a bare `AtmSwitch` is the caller's.** `CellAction::DeliveredUp` returns
    the cell in the result; the `atm_switch` process model has no higher layer to give it to, so
    in a switch-only node such a cell is destroyed. A scenario that terminates a VC on a switch
    needs a host there.
15. **No cell-level link model.** A link is a stream pair with a propagation delay, and the
    sending port charges the serialisation. There is no physical-layer framing, no SONET/SDH
    overhead, no idle-cell insertion and no HEC calculation or correction — the HEC field exists
    and is never computed, as in the reference.
16. **Weighted round robin is per-cell, not per-bit.** A VC's weight counts cells, which for
    fixed-size cells is the same thing; there is no deficit accounting and no WFQ.
17. **Only two of the nine UPC schemes are exercised end to end.** The CBR scheme (one bucket,
    discard) and VBR1 (peak discards, sustained tags) are tested through a running switch; the
    other seven are exercised only by the unit tests of the buckets they are built from. The
    *pairing* is no longer in doubt - a review re-read the reference's scheme table and confirmed
    all nine, including which bucket is bucket 1, whether the CLP=0 bucket or the aggregate is
    consulted, and the order, and found the pairing as implemented - but running a scheme through
    a switch is still a different check from reading its table.
    The determinism review, reading the same table independently, agreed on the pairing and
    added the practical form of this item: if a scenario depends on CBR0, CBR0TAG, VBR2,
    VBR3, ABR or UBR1 specifically, check the pairing before trusting its numbers.
18. ~~**No ThreadSanitizer run.**~~ **Closed, by both reviews independently.** The suite
    was built in a separate tree with `-DNETLAB_SANITIZE=OFF -DNETLAB_TSAN=ON` (ASan and
    TSAN cannot share a binary) and run whole: all assertions pass, exit 0, and **zero**
    `WARNING: ThreadSanitizer` lines, in 79 s. The determinism tests in the suite run the
    four-thread, four-partition path, so the race check has real threads to look at and
    not only single-threaded code. The whole tree's TSAN suite reports no race either.
    The argument that had been offered in place of a measurement - that the module's
    mutable state is per module and the setup registries are read-only during a run -
    held. Section 14 has the numbers.
19. **The cell loss ratio's denominator is per switch, not per network.** The reference counts a
    cell as "sent" once, where it enters the network, into counters global to the whole
    simulation; we count it once per switch it crosses, into that switch's own counters. Over an
    N-switch path our denominator is about N times larger and our ratio correspondingly smaller,
    and the three-switch end-to-end scenario is exactly that case. The reference's own form needs
    a network-wide counter mutated during the run, which would make the written series depend on
    the order partitions reach it; that is not a trade this tree makes for a statistic. Also, the
    reference leaves signalling and control-channel cells out of both terms and we leave them out
    of neither. Section 9.5.
    **Found independently by both reviews**, which is the strongest evidence in this document
    that it is real. The determinism review traced where the reference increments each
    counter: the sent counter by the ATM layer at the SOURCE as a cell enters the network,
    the discarded counter by whichever switch or translation stage drops it.
20. **Delay samples are accumulated per host, not per call.** The reference keeps its delay sum
    and sum of squares on the call descriptor, so the variance a cell's `… Delay Variation`
    sample carries is the variance of *that connection's* delays; ours is the variance of every
    cell this host terminated (and, for the per-class names, of that class). With one connection
    per class the two agree; with several they do not. Its global counters are process-wide where
    ours are per node. Section 9.1.
21. **The per-switch statistics are dimensioned per port, not per queue.** The names are the
    reference's letter for letter, but ten of the eleven are registered per queue there, with a
    dimension string naming the port, the buffer pool and the queue index. `Cell Latency (secs)`
    is worse than a dimension mismatch: in the reference it is a latency drawn from a configured
    distribution, an input, and ours is a measurement. Section 9.3.
22. **The discard thresholds are fractions of the port, not cell counts on the queue.** The
    reference compares an absolute cell count, strictly greater-than, against the occupancy of
    the VC's own queue; we compare a fraction, at-or-above, against the whole port's occupancy.
    On a port with one VC the difference is a knife edge; on a port with ten it is a different
    discard policy. Section 7.
23. **`Policer` fills an unset PCR0 or SCR0 from the aggregate rate; the reference does not.**
    With the CLP=0 rate left at zero the reference computes an increment of `1/0`, which makes
    every CLP=0 cell after the first non-conforming on that bucket. Treating the CLP=0 rate as
    equal to the aggregate one is a deliberate deviation and the better behaviour, but it is a
    deviation: a scenario that leaves `pcr0` unset under CBR0, CBR0TAG, VBR2 or VBR3 will not
    match.
24. **The ICI of the stream interrupt is not consulted for a next hop.** The AAL reads the next
    hop from a field of the SDU and from an ICI *attached to the SDU*; it does not look at the
    ICI the sending process installed, which is where an OPNET-style higher layer puts it and
    which arrives with the interrupt rather than with the packet. In this tree the ip module
    writes the field, so nothing is broken today, but a higher layer written to the reference's
    habit would be ignored.
25. **The 600-second reassembly flush is an idle check, not a timer.** A stale partial PDU is
    noticed by the next cell on its connection rather than by a scheduled event, so a connection
    that goes silent never records the timeout and the `timeouts()` counter under-reports.
    Section 4.4 has the detail.
    The determinism review found this one independently as well.
26. **`BT` is clamped at zero and the division guarded; the reference does neither.** A contract
    with SCR above PCR gives the reference a negative burst tolerance and a class that carried
    nothing gives it `0/0`. Both of ours are the safer answer and neither is the same answer.
27. **A packet that is not a cell breaks a port's counter identity.** `AtmSwitch::arrive`
    increments `cells_dropped` and charges 424 bits to `bits_dropped` without first counting the
    packet as received, so `cells_rcvd == cells_sent + cells_dropped` fails by one for each such
    packet, and the 424 bits are invented for something whose size was never read. It cannot
    happen in a scenario this module builds - a stream has to be wired by hand to produce it -
    and the reference has no answer for it, so it is pinned by a test and left alone rather than
    changed on a guess.
28. **`add_pvc` marks every source connection the host's default.** A host given two PVCs by
    `add_pvc` therefore has two "defaults", which contradicts the comment that says a host has at
    most one. `connection_for` returns the first match, so nothing observable changes today, and
    the scenario parser sets the default explicitly instead - but the invariant is not enforced.
    `AtmSwitch::add_connection` likewise does not check that a `conn_ref` is unique; duplicates
    would share one policer, one queue VC and one counter row. `AtmBuilder::next_ref()` is what
    keeps that from happening, not a check.
29. **`LeakyBucket` keeps its state in `double` seconds.** The kernel's time is integer
    picoseconds, but a bucket's `X` and `LCT` are doubles, so bucket arithmetic loses picosecond
    resolution in a run long enough for the exponent to matter. It is deterministic - the same
    inputs give the same answer on every partition and thread count, which the determinism tests
    check - but it is not the kernel's precision.

The items below were added by the determinism, concurrency and cost review of this branch.
None of them is a correctness defect: they are the cost of the module as measured, and the
places where a model builder's choice - how many statistics, how many partitions, how many
cells in flight - is what decides whether a run is affordable. Items 17, 18, 19 and 25 above
were found by both reviews and are recorded there once.

30. **Writing all five class cell-loss ratios on every cell arrival is the module's largest
    cost.** Measured (section 14.1): the module writes **24.4 statistic samples per cell** and
    retains **670 to 760 bytes per cell** for the whole run, because `op_stat_write` keeps every
    sample. Five of those 24.4 are the class CLRs, four of which cannot have changed; eight more
    are the `1.0` then `0.0` impulse pairs of the four traffic counters. The retention is linear
    in cells x switches and never released, so a long loaded run is memory-bound long before it
    is CPU-bound: 8 switches at 21 000 cells already costs 129 MB. Reducing it means changing
    which samples the statistics carry, which is a fidelity decision and is deliberately not
    taken by a determinism review.
31. **A partitioned ATM run is slower than a serial one, not faster.** Measured (section 14.1) on
    four switches and four flows in a release build: 1 partition / 1 thread is 0.84 s, and
    8 partitions / 8 threads is 9.05 s - 10.7x worse - because `process::NetworkConfig`
    leaves `end_lookahead` at 0, the kernel turns that into `max_run_ahead = 0`, and a 1 s run
    then takes 446 001 windows (one barrier per distinct event time) instead of one. Raising the
    run-ahead to the links' 100 us cuts that to 8 001 windows and the 8-thread time to 1.41 s,
    still 1.7x worse than serial: an ATM scenario of this shape is a narrow chain, about a
    hundred events per window spread over eight partitions, and there is not enough width for
    threads to pay for their barriers. Partitioning this module buys determinism coverage, not
    speed. A wide scenario - many independent host pairs - was not measured. The concrete thing
    to do about it: **this module never calls `op_sim_end`** (checked - there is no call anywhere
    in it, where the reference's switch does call it, for an invalid buffer priority scheme), so
    the run-ahead cap is paying for a guarantee the module does not use. A scenario builder may
    set `end_lookahead` to its smallest cross-partition stream delay and lose nothing; the
    determinism tests in section 13.1 do exactly that, at 1, 50 and 100 µs, and the answers do
    not move. Whether to make that the module's default is a decision for whoever owns
    `process::NetworkConfig`, not for this module's reviewer.
32. **`AtmSwitchProcess::arrival_time_` grows with the cells in the switch and is keyed by packet
    id.** The entry is erased when the cell's last bit leaves, so the map is bounded by the cells
    inside the switch - but a cell still queued when the run ends leaves its entry behind, and
    the per-cell `std::map` insert and erase is one allocation each on the hot path. A small
    ring indexed by a per-cell slot would cost nothing. Related: now that a configured lookup
    delay really is charged, a cell waiting for its lookup when the run ends is in neither a
    queue nor `in_flight_`, so `AtmSwitchProcess::cells_in_flight()` does not see it and the
    per-port identity `cells_in == cells_sent + cells_dropped` can be short by the cells in
    lookup. With the default zero lookup delay there are none, which is why the end-to-end
    conservation test still balances exactly.
33. **The input port of an arriving cell is found by a linear scan of the port table.**
    `arrival_enter` walks `setup_->in_strm` looking for the stream the interrupt came in on, so a
    32-port switch compares up to 32 entries per cell. Measured per-cell cost does not blow up
    (section 14.1 shows 4 to 128 VCs on one egress port costing 1.7x, not 32x, so nothing here is
    quadratic) but the scan is avoidable with a stream-to-port map built in `init`.
34. **`Aal5Reassembler::accept` copies the whole CPCS-PDU out of every cell of a run, where only
    the closing cell's copy is ever read.** `cell.get_packet(cell_fd::payload)` returns a
    `Packet` by value, so a 22-cell PDU costs 22 copies on the receive path instead of one. The
    one-line change — take the copy only when the AUU bit is set — was written, measured and
    **deliberately reverted**: the difference was 0.96 M against 0.93 M events/s and 17.08 against
    17.31 MB, both inside the noise of a shared machine at load average 15, and an unmeasurable
    micro-optimisation to another agent's hot path is not what a review should leave behind. It is
    recorded here so the next person can take it with a proper measurement.
35. ~~**Five of the eleven `ATM Switch.*` statistic names are ours, not the reference's.**~~
    **WITHDRAWN on 2026-12-17. The claim was wrong, and section 9.3 was right all along: all
    eleven names are the reference's, letter for letter.**

    The error was in the method, and it is worth recording because it is easy to repeat. The item
    was written from a grep of the extracted library for the literal string `ATM Switch.` — the
    group, a dot, the name — which found six. But the reference registers the other five through
    a **dimensioned** registration that takes the group name and the statistic name as **two
    separate arguments**, so the joined string never appears anywhere in the file and a grep for
    it cannot find them. Reading the registrations instead of grepping for the joined name shows
    all eleven: `Cell Latency (secs)`, the six `Traffic Sent`/`Received`/`Dropped` counters in
    their packets and bits forms, `Buffer Usage (packets)`, `Buffer Usage (bytes)`,
    `Queuing Delay (sec)` and `Queue Delay Deviation (sec)`.

    Two further things the withdrawn item got wrong. It said the four `Buffer Usage` / delay names
    exist only in the reference's **IP Interface** group — they exist in both, and the ATM switch
    registers its own. And it said the reference registers the traffic counters at dimension index
    0, one set for the whole switch, against our one set per port: both forms exist in the
    reference, the index-0 ones on its ATM **cloud** device and the dimensioned ones on a switch
    with ports, which is exactly what section 9.3 already says.

    **What survives, and it is the only part that was ever actionable:** the *dimension* still
    differs. The reference dimensions the ten statistics other than `Cell Latency` per **queue**;
    ours are per **port**. And `Cell Latency (secs)` is still a different quantity on each side —
    an input drawn from a distribution there, a measurement here. Section 9.3 states both, with
    the evidence, and is the entry to trust.

    The lesson for the next fidelity check: **a statistic name that is assembled from parts at
    registration cannot be found by searching for the assembled name.** Grepping the install for
    a joined string proves nothing when it comes back empty.

36. **The AAL5 CRC serialises the whole SDU twice per PDU, once on each side.** `crc_image`
    calls `Packet::to_bytes()`, which allocates and fills a byte vector of the SDU, and the pad
    octets are fed to `crc32_update` one byte at a time in up to 47 separate calls. It is O(SDU)
    per PDU in each direction rather than O(1), which for a 1500-octet SDU is 1500 bytes copied
    and CRC'd twice. This is a consequence of open item 13 (we check a CRC the reference does
    not) and would disappear with it.

### `state_vars` describes our own state (2026-12-17)

This module's `FsmDef::state_vars` (and `temp_vars`) list the members its own classes declare, in
our names and our C++ types — not the reference's state-variable block, which is C in the
reference's header types and identifiers. `sim/CONTRACT.md`'s clean-room rule enumerates what may
be taken from the installation and a declaration is not on that list. The convention is in
`sim/docs/model-authoring.md`; the change and what it was measured against are in
`sim/docs/validation.md` section 28.
