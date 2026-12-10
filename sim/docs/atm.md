# `atm` — ATM: cells, AAL5, switching, traffic management

Library `netlab_atm`, namespace `netlab::atm`, module `sim/modules/atm`.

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
round robin and weighted round robin and errors out on anything else (F12).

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

Discard: four thresholds (CLP0/CLP1 × EPD/PPD) as the reference has them (F13). Early packet
discard activates only at the first cell of a PDU and then discards every cell of it including
the AUU cell; partial packet discard keeps the AUU cell so the receiver still sees where the PDU
ended. Both states, and the "a PDU is in progress" flag, clear together on the AUU cell —
getting that wrong turns one congested instant into a permanently broken VC, which is exactly
the bug the tests caught. A management cell (OAM, RM) is never marked, never subject to a
threshold and never touches the PDU state; only a full buffer stops it.

EFCI is set on the way in, where the queue the cell will wait in is known.

## 8. The process models

### 8.1 `atm_switch`

States `init` (forced), `idle`, `arrival` (forced), `transmit` (forced). `init` reads the
`SwitchSetup` installed for this module, adds the ports and cross-connects, and registers the
per-port and per-class statistics with their dimensions and annotations.

Each port is a server. When it is idle and the queue is not empty it takes one cell, holds it for
one cell time (424 bits over the port rate), and hands it to the link when the last bit has
gone. So a hop costs one cell serialisation plus the link's propagation delay. Measured over a
three-switch PVC at OC-3 with 100 µs links: the minimum cell delay is 410.905 µs, which is
4 × 100 µs + 4 × 2.726 µs, and the maximum is exactly one more cell time, the second cell of
each two-cell PDU waiting behind the first.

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
`ATM.AAL5 Delay Variation`. The delay-variation series is the standard deviation of the delay
series so far, and a test recomputes it from the samples to prove it.

### 9.2 Per service class (F4)

Indexed in the order CBR, RT_VBR, NRT_VBR, ABR, UBR: `ATM.<TAG> Cell Delay (sec)`,
`ATM.<TAG> Cell Delay Variation`, `ATM.<TAG> Cell Loss Ratio`.

### 9.3 Per switch port (F14)

`ATM Switch.Cell Latency (secs)` — note "secs", not "sec" —
`ATM Switch.Traffic Sent (packets/sec)`, `... Sent (bits/sec)`, `... Received (packets/sec)`,
`... Received (bits/sec)`, `... Dropped (packets/sec)`, `... Dropped (bits/sec)`,
`ATM Switch.Buffer Usage (packets)`, `... (bytes)`, `ATM Switch.Queuing Delay (sec)`,
`ATM Switch.Queue Delay Deviation (sec)`.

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

Discarded over **offered**, not over offered plus delivered. This was wrong in the first draft
of the module and was corrected against the reference's own expression. A cell is counted as
offered exactly once, immediately after its connection resolves — which is also why a cell on an
unknown VC is counted nowhere.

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
`-O0` with ASan and UBSan on, and the whole module is 85 test cases and 3571 assertions:

| Figure | Where |
|---|---|
| padding table, length-check invariants, loss scenarios | `test_aal5.cpp` |
| 0.081 vs 0.082 burst tolerance, `ADADADAD`, period-3 trace, MBS edge | `test_gcra.cpp` |
| 0 CBR waits over one slot in 300 slots | `test_queueing.cpp` |
| 410.905 µs floor over three switches | `test_endtoend.cpp` |
| CBR worst 412 µs, UBR worst 237 ms, CLR 0 vs > 0.3 | `test_endtoend.cpp` |
| 100 kB signature identical over 6 partition/thread combinations | `test_endtoend.cpp` |
| 22 cells for a 1020-octet datagram, 23 when fragmented | `test_ipoveratm.cpp` |
| 22 cells for a 1028-octet UDP/IP datagram, `UDP.Session Delay (sec)` to 5 ns | `test_udpoveratm.cpp` |
| 503 PDUs / 1006 cells from the text scenario | `test_scenario.cpp` |

The whole tree, not only this module, was built and run under both compilers at this commit.
GCC 15: `100% tests passed, 0 tests failed out of 30`, 1962.69 s. Clang 21.1.8:
`100% tests passed, 0 tests failed out of 30`, 1618.57 s. Both builds are warning-free under
`-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror` with ASan and UBSan on. The per-test
wall-clock limit was raised from ctest's default 1500 s to 4000 s for those two runs, because
the machine was carrying a load average near 50 from other work; that limit is a stopwatch, not
an assertion, and nothing a test checks was changed.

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
| F9 | GCRA | strict `<` against the limit, and the SCR limit is **BT alone**, not BT + CDVT |
| F10 | UPC | nine schemes, five configurations, three actions, four parameter sets; tagging sets CLP=1 |
| F11 | translation | VP switching rewrites only the VPI; VC switching rewrites both |
| F12 | scheduling | round robin and weighted round robin only; anything else is a fatal error |
| F13 | discard | four thresholds, CLP0/CLP1 × EPD/PPD; EPD takes the whole PDU, PPD keeps the AUU cell |
| F14 | switch statistics | eleven names, including `Cell Latency (secs)` with that spelling |
| F15 | AAL5 statistics | `ATM.AAL5 Delay (sec)`, `ATM.AAL5 Delay Variation` |
| F16 | lookup delays | separate VC and VP lookup delays, the VP lookup cheaper |
| F17 | cell loss ratio | discarded over **offered**, not over offered plus delivered |
| F18 | IP over ATM | IP-interface-over-AAL5 with configured PVC/SVC/PVX; ATMARP is an example model with a static table; LANE is a separate suite; CDVT defaults to 1.0 s |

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
   wrong answer.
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
17. **Only two of the nine UPC schemes are exercised end to end.** The bucket pairing of all nine
    - which bucket is bucket 1, which is bucket 2, whether the CLP=0 bucket or the aggregate is
    consulted, and in which order - was transcribed from reading the reference's scheme table,
    not measured against it. The CBR scheme (one bucket, discard) and VBR1 (peak discards,
    sustained tags) are tested through a running switch; the other seven are exercised only by
    the unit tests of the buckets they are built from. If a scenario depends on CBR0, CBR0TAG,
    VBR2, VBR3, ABR or UBR1 specifically, check the pairing before trusting the numbers.
18. ~~**No ThreadSanitizer run.**~~ **CLOSED by the determinism review.** `netlab_atm_tests`
    was built and run under GCC 15 with `-DNETLAB_SANITIZE=OFF -DNETLAB_TSAN=ON` and passed in
    79 s with no race reported, and the whole tree's TSAN suite reports no race either. See
    section 14.2 for the counts and for the one unrelated gate that times out under TSAN.
19. **The per-class cell loss ratio is a per-switch quantity here and a network-wide one in the
    reference, and our denominator counts a cell once per hop.** The reference keeps
    process-wide accumulators: the sent counter is incremented by the ATM layer at the SOURCE as
    a cell enters the network, the discarded counter by whichever switch or translation stage
    drops it, and the statistic is written with the class of one cell - on a discard, and on the
    cell's final acceptance at its destination. Ours keeps the pair per switch, counts a cell as
    offered at every switch that resolves it, and writes all five classes on every arrival. On a
    one-switch scenario the two agree; over an n-hop PVC our denominator is about n times larger
    and the ratio correspondingly smaller. It is NOT fixed here, and the reason is architectural
    rather than lazy: the reference's accumulator is a file-scope global, which in a partitioned
    deterministic kernel is exactly the shared mutable state the contract forbids. A faithful
    network-wide CLR needs a deterministic cross-partition reduction, which is shared
    infrastructure and a design decision, not an ATM detail.
20. **Writing all five class cell-loss ratios on every cell arrival is the module's largest
    cost.** Measured (section 14.1): the module writes **24.4 statistic samples per cell** and
    retains **670 to 760 bytes per cell** for the whole run, because `op_stat_write` keeps every
    sample. Five of those 24.4 are the class CLRs, four of which cannot have changed; eight more
    are the `1.0` then `0.0` impulse pairs of the four traffic counters. The retention is linear
    in cells x switches and never released, so a long loaded run is memory-bound long before it
    is CPU-bound: 8 switches at 21 000 cells already costs 129 MB. Reducing it means changing
    which samples the statistics carry, which is a fidelity decision and is deliberately not
    taken by a determinism review.
21. **A partitioned ATM run is slower than a serial one, not faster.** Measured (section 14.1) on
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
22. **`AtmSwitchProcess::arrival_time_` grows with the cells in the switch and is keyed by packet
    id.** The entry is erased when the cell's last bit leaves, so the map is bounded by the cells
    inside the switch - but a cell still queued when the run ends leaves its entry behind, and
    the per-cell `std::map` insert and erase is one allocation each on the hot path. A small
    ring indexed by a per-cell slot would cost nothing. Related: now that a configured lookup
    delay really is charged, a cell waiting for its lookup when the run ends is in neither a
    queue nor `in_flight_`, so `AtmSwitchProcess::cells_in_flight()` does not see it and the
    per-port identity `cells_in == cells_sent + cells_dropped` can be short by the cells in
    lookup. With the default zero lookup delay there are none, which is why the end-to-end
    conservation test still balances exactly.
23. **The input port of an arriving cell is found by a linear scan of the port table.**
    `arrival_enter` walks `setup_->in_strm` looking for the stream the interrupt came in on, so a
    32-port switch compares up to 32 entries per cell. Measured per-cell cost does not blow up
    (section 14.1 shows 4 to 128 VCs on one egress port costing 1.7x, not 32x, so nothing here is
    quadratic) but the scan is avoidable with a stream-to-port map built in `init`.
24. **`Aal5Reassembler::accept` copies the whole CPCS-PDU out of every cell of a run, where only
    the closing cell's copy is ever read.** `cell.get_packet(cell_fd::payload)` returns a
    `Packet` by value, so a 22-cell PDU costs 22 copies on the receive path instead of one. The
    one-line change — take the copy only when the AUU bit is set — was written, measured and
    **deliberately reverted**: the difference was 0.96 M against 0.93 M events/s and 17.08 against
    17.31 MB, both inside the noise of a shared machine at load average 15, and an unmeasurable
    micro-optimisation to another agent's hot path is not what a review should leave behind. It is
    recorded here so the next person can take it with a proper measurement.
25. **The 600-second AAL5 reassembly flush is lazy, not a timer.** `intrpt_code::kReassemblyTimer`
    is declared and never used: the timeout is evaluated in `Aal5Reassembler::accept`, when the
    *next* cell on that VC arrives. A VC that goes silent in the middle of a PDU is therefore
    never flushed, its cells are never added to `cells_discarded_`, and the partial PDU it holds
    is retained for the rest of the run (bounded by the number of terminated VCs). The reference's
    buffer uses a timed flush with auto-flush, so its discard statistics move at the timeout
    instant whether another cell arrives or not. The lazy form is better for determinism — it
    creates no event at all — and worse for fidelity, and the module document previously called it
    a timer.
26. **Five of the eleven `ATM Switch.*` statistic names are ours, not the reference's, and the
    other six are dimensioned differently.** Fact F14 says all eleven were read off the install.
    A grep of the whole extracted library for the literal `ATM Switch.` returns exactly **six**
    names: `Cell Latency (secs)`, and `Traffic Sent` / `Traffic Received` / `Traffic Dropped`
    — and of those three, only `Traffic Dropped (packets/sec)` exists, not a bits/sec twin. The
    remaining four names this module registers under the `ATM Switch.` group — `Buffer Usage
    (packets)`, `Buffer Usage (bytes)`, `Queuing Delay (sec)` and `Queue Delay Deviation (sec)` —
    do exist in the reference, in the **IP Interface** group (`ip_output_iface`), not in the ATM
    switch's. Dimensioning differs too: the reference registers `Cell Latency (secs)` with no
    index (one per switch, which we match) and the five traffic counters with dimension index
    **0** — one set for the whole switch — where we register one set per port. Since the only
    reason to copy a name is that the validation harness compares by name, five of our eleven
    will never match anything on the reference side and the six that do will be compared against
    a different dimension. Renaming or re-dimensioning a statistic changes every series the
    harness reads, so it is not done by a determinism review; it is recorded with the evidence so
    the fidelity owner can decide.
27. **The AAL5 CRC serialises the whole SDU twice per PDU, once on each side.** `crc_image`
    calls `Packet::to_bytes()`, which allocates and fills a byte vector of the SDU, and the pad
    octets are fed to `crc32_update` one byte at a time in up to 47 separate calls. It is O(SDU)
    per PDU in each direction rather than O(1), which for a 1500-octet SDU is 1500 bytes copied
    and CRC'd twice. This is a consequence of open item 13 (we check a CRC the reference does
    not) and would disappear with it.
