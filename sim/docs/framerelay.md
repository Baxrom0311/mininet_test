# Module `framerelay` — Frame Relay as process models

Library `netlab_framerelay`, namespace `netlab::framerelay`. Everything here is a process model on
`netlab::process`: a static FSM table, executives bound by name, and the kernel reached only
through the `op_*` KP layer.

This module was written against the behaviour of the reference simulator's Frame Relay model suite,
studied read-only on the server and on the Windows VM. No reference code, text, model file, header
or API symbol is reproduced anywhere in this repository; what is recorded below is behaviour,
structure, attribute names, statistic names, formulas and numbers, which are facts.

Sections 1–4 are what the code does. Section 5 is the reference behaviour each decision rests on,
with how it was established. Section 6 is the statistic table. Section 7 is the measured numbers.
Sections 8–10 are what is **not** implemented, ending with a numbered list of open items.

---

## 1. Processes

| Model name | Class | Role |
|---|---|---|
| `fr_access` | `FrAccess` | the access device (FRAD): encapsulation, per-PVC rate enforcement, traffic shaping, per-port serialisation, delivery up |
| `fr_switch` | `FrSwitch` | the switch: per-hop DLCI translation, FECN/BECN marking, the congestion discard ladder, per-port serialisation |

`register_models(Network&)` registers both plus the three formats. Both FSMs are
`init` (forced) → `idle` (unforced), and both take a `begsim` interrupt: without it the FSM would
spend its first stream interrupt entering its initial state and the frame that caused that
interrupt would never be read out of the stream.

`fr_access` stream layout: stream 0 is the higher layer; port *p* is stream *p* + 1.
`fr_switch` stream layout: port *p* is stream *p*.

## 2. The frame

`fmt_name::kFrFrame` (`"fr_frame"`), declared in `formats.hpp`:

| Field | Bits | Note |
|---|---|---|
| `begin_flag` | 8 | charged |
| `DLCI` | 10 | `uint_`, 0–1023 — see deviation FR-D1 |
| `C/R` | 1 | |
| `EA` | 2 | both address-extension bits as one field, as the reference declares them |
| `FECN` | 1 | |
| `BECN` | 1 | |
| `DE` | 1 | |
| `control` | 8 | UI, `0x03` |
| `PAD` | 8 | always charged, value `0x00` |
| `NLPID` | 8 | `0xCC` for IPv4, `0x80` for SNAP |
| `snap_oui` | 24 | present only in SNAP encapsulation — ours, see FR-D2 |
| `snap_pid` | 16 | as above |
| `information` | packet | declarative; the payload travels through `encapsulate()` |
| `FCS` | 16 | |
| `end_flag` | 8 | charged |

The charged overhead is therefore **72 bits (9 octets)** for NLPID encapsulation and 112 bits for
SNAP, both `static_assert`ed in `constants.hpp` against the sum of the field widths. A frame is
built with `make_frame()` or `init_frame()` and its charged size fixed with
`set_abstract_size(fr_header_bits(enc))`, which is the house pattern (`ethernet`'s
`refresh_frame_size`) and keeps the payload from being counted twice.

The Q.922 Annex A two-octet address field is encoded and decoded by `encode_address` /
`decode_address`:

```
octet 0:  DLCI[9:4] (6 bits) | C/R | EA=0
octet 1:  DLCI[3:0] (4 bits) | FECN | BECN | DE | EA=1
```

`encode_address_checked` and the `decode_address` overloads report `AddressErrc::DlciTooWide`,
`Truncated`, `FirstEaSet` and `SecondEaClear`. `tests/test_address.cpp` compares the encoder with a
by-hand layout for **all 1024 DLCI values × 16 combinations of C/R, FECN, BECN and DE**.

## 3. PVCs and switching

DLCI is link-local. `SwitchTable` maps `(incoming port, incoming DLCI) → (outgoing port, outgoing
DLCI)` over an ordered `std::map`, so iteration order never depends on hashing or on pointers.
`add_bidirectional` rolls back a half-built pair rather than leaving one direction installed.

PVCs are static, built from the model. There is no signalling of any kind — see fact F9 and open
item 1.

An **unknown DLCI** is destroyed: the switch writes a log line, counts the frame in
`dropped_no_pvc`, writes the residual-error-rate statistic and destroys the frame. Nothing is
flooded, nothing is answered to the sender and no mapping is learned. The receiving FRAD does the
same with a DLCI that matches none of its PVCs.

## 4. Rate enforcement

`policer.hpp` / `policer.cpp`. For a PVC with CIR, Bc and Be the measurement interval is

```
T = Bc / CIR
```

and the mechanism is a **bit usage counter**, not a token bucket:

1. the frame's whole charged size is added to the counter **first**;
2. if the counter is now **strictly greater than** Bc + Be, the frame is discarded;
3. otherwise, if it is **strictly greater than** Bc, DE is set and the frame is forwarded;
4. otherwise the frame is forwarded unchanged.

The counter is reset to zero at each interval boundary and a discarded frame's bits are **never
refunded**, so once an interval has passed Bc + Be every later frame in that interval is discarded
whatever its size. The interval lattice is anchored at the process's start time, not at the first
frame, and is advanced by integer picosecond division
(`k = (now - interval_start) / interval`), so it cannot drift with the partition or thread count.

Two things drive the lattice: the per-PVC Tc self-interrupt, and `offer()` itself, which closes
any interval the timer has not got to (the reference's timer-efficiency mode). Both can land on
the same picosecond, because a frame can be offered at exactly a boundary, and which of the two
interrupts the kernel delivers first depends on the module's object id. `close_interval` therefore
has to recognise an interval `offer()` has already closed: it reports what that interval reached,
leaves the boundary frame's bits in the interval they belong to and does not move the anchor a
second time. Getting that wrong put the interval in progress one T in the *future* for the rest of
the run; see deviation FR-D7 for the one place where the two paths still disagree with the
reference, and `tests/test_review_fidelity.cpp` for the cases that pin it.

Parameter classification (`classify()`), matching fact F4:

| Parameters | Mode | T |
|---|---|---|
| CIR > 0, Bc > 0, Be ≥ 0 | `Policed` | Bc / CIR |
| CIR = Bc = Be = 0 | `ZeroCir` | effectively never (`SimTime::max()`) |
| CIR = 0 with a non-zero burst | `ZeroCir` | 1.0 s |
| anything else | `Invalid`, logged, coerced to `ZeroCir` | — |

In `ZeroCir` **every frame is tagged DE and none is discarded**, and no Tc timer is scheduled at
all, because there is no interval to measure over.

**Traffic shaping** is the other mode, and its credit behaves the opposite way round: it starts at
**zero**, is topped up by `Byte Increment` each interval, is capped at `Limit`, and frames **wait**
in a bounded queue instead of being dropped. The automatic values are
`byte_increment = max(Bc/8, 125)` and `traffic_limit = byte_increment + Be/8`. A frame needs
`size / 8` **whole bytes** of credit, truncated, and is released when the credit is greater than
or equal to that, which is what the reference compares.

A shaping PVC is only credit-gated while it is `Policed`. A **zero-CIR** PVC is not, whether
shaping is configured on it or not: it has no measurement interval, so no credit would ever
accrue and the PVC would swallow every frame of the run. The reference's transmit handler tests
for the zero-CIR case *before* it looks at the credit and sends the frame straight out with DE
set, and so does this module. The per-PVC queue bound (`VC Queue Size`) still applies; here 0
means unbounded, which is this module's convention and not the reference's.

Congestion marking at the switch, in the order the reference applies it per arrival: translate the
DLCI → set FECN/BECN → test the discard ladder → enqueue.

* **FECN** is set when the **outgoing** port is congested — the frame is travelling *into* the
  congestion.
* **BECN** is set when the **incoming** port is congested — the frame is travelling *away from*
  it, which is how the notification reaches the sender that is causing the trouble.
* No notification frame is ever generated. Every FECN and BECN rides on a frame that was already
  travelling, which `tests/test_congestion.cpp` asserts by checking that the switch's frames in
  equals frames out plus drops.

The discard ladder uses the reference's six fractions of the per-subqueue buffer capacity:
congested at 0.7, discard DE at 0.8, discard everything at 0.9; and on the way down, stop
discarding everything at 0.7, stop discarding DE at 0.6, uncongested at 0.5.

**There is no hysteresis on discarding**, and an earlier version of this document was wrong to say
there was. Which of the three bands a frame falls in is decided from the buffer's occupancy at the
instant it arrives and from nothing else: a buffer that has been over 0.9 and falls back to 0.85
accepts an unmarked frame again immediately, rather than staying in the discard-everything state
until it drops below `Stop discarding all frames`. That is what the reference does too - its own
`discard_DE_status` and `discard_all_status` flags are written on every decision and read only to
decide whether anything changed, never to decide whether to discard, whatever its attribute
descriptions promise (fact F6). The one pair of thresholds with memory is the congested /
uncongested pair: a port is congested from `Enable congestion status` until it falls below
`Disable congestion status`, and that is the flag that drives FECN and BECN.
`tests/test_review_fidelity.cpp` pins the behaviour from a hand-computed buffer trace, so that
nobody turns it into a hysteresis ladder and quietly stops matching the reference.

---

## 5. Reference behaviour this rests on

Each of these was established read-only: the model sources and attribute records on the server
under `~/opnet_std/std/frelay/` (39 files), and the Windows installation through `~/bin/winrun`.
Nothing from either is reproduced here.

**F1 — the frame format.** The fields are, in declaration order: begin flag (8), DLCI (10, signed,
default −1), command/response (1), extended address (2 — **both** EA bits as one field), FECN (1),
BECN (1), DE (1), control (8), PAD (8, unset), NLPID (8), information (packet, inherited), FCS
(16), end flag (8). The sum is **72 bits**. Flags **are** charged and the FCS is 16 bits — the
question the task flagged as likely to bite, answered. Only the **two-octet** address form exists:
there is no 3- or 4-octet form anywhere in the suite, so the DLCI is always 10 bits. There are no
SNAP fields at all.

**F2 — policing is per-PVC, and it is a bit usage counter.** It is held per connection, not per
port. The counter is incremented by the frame's total size *before* the comparisons, both
comparisons are strict, and a discarded frame's bits stay in the counter. This is the single most
load-bearing fact in the module and it inverts the usual intuition: see F3.

**F3 — T = Bc/CIR, and the buckets start full.** The interval is Bc/CIR (the source cites
ANSI T1.606a-1992). The counter starts at 0 and is reset to 0 each interval, which means the full
Bc + Be allowance is available in the **first** interval — the task's "do the buckets start full or
empty?" has opposite answers for the two mechanisms: the policing counter behaves as a full bucket,
and the **shaping** credit genuinely starts empty. The first interval timer is scheduled at
`start + T` with the process's start time recorded, so the lattice is anchored at process start.

**F4 — parameter classification.** As tabulated in section 4. In the zero-CIR path the code sets
DE on every frame and never discards. A comment in the reference source claims the opposite ("none
marked DE"); its own code contradicts it, and the code is what runs, so the code is what this
module reproduces.

**F5 — an unknown DLCI is destroyed.** The switch looks up (incoming stream, incoming DLCI); on a
miss it logs, increments a destroyed-frame count, writes the residual-error-rate statistic and
destroys the frame. No flooding, no reply, no learning.

**F6 — the switch's congestion machinery.** Per-subqueue buffer. Read from the raw attribute
records: buffer capacity per subqueue **1,024,000 bits**; enable congestion status **0.7**; start
discarding DE frames **0.8**; start discarding all frames **0.9**; stop discarding all frames
**0.7**; stop discarding DE frames **0.6**; disable congestion status **0.5**; network action on
the DE bit enabled by default. FECN is driven by the outgoing port's status and BECN by the
incoming port's. The discard decision itself reads only the current occupancy: the three status
flags the reference keeps per subqueue are written but never consulted in it, so the `Stop ...`
thresholds change nothing except when those flags are cleared. Only the congested flag is read -
by the FECN/BECN code.

**F7 — the statistic names.** Taken from the registration call sites and macros; the full list is
section 6. The important negative result: there is **no** per-PVC drop count, **no** DE-tagged
count, **no** FECN/BECN count and **no** queue-size statistic. BECN, FECN and DE are 0/1 *status*
series written once per arriving frame, and loss appears only as a residual error rate. The task's
assumed list of statistics is not the reference's list; section 6 says what was done about that.

**F8 — the link types. Not re-confirmed; treat it as unchecked.** The claim is that the reference
ships six Frame Relay point-to-point link models (DS0, DS1, E1, E3, T1, T3) plus an advanced one,
with a `DLC Identifier` link attribute defaulting to −1. A review pass could not reproduce it. The
local read-only extract contains no link model at all (39 files, none `.lk.m`), and a directory
listing on the VM found exactly **one** `.lk.m` anywhere under the model tree whose path mentions
Frame Relay — the advanced one. The follow-up that would have read that file's attributes came
back with output belonging to another job, so nothing was learnt from it either. Either the six
rate variants live somewhere these two searches did not reach, or they do not exist; until someone
settles it, nothing in this module should rest on F8. Nothing currently does: link data rates here
come from the module's own `port rate` attribute (section 9, open item 13), not from a link model.

**F9 — there is no LMI.** A search across every file of the suite for LMI, Q.933 and Annex D found
nothing. PVC setup is done with proprietary in-band administrative frames that build the switching
tables at run time. Static PVCs from the model are therefore the faithful design, not a shortcut —
but this module does not implement the administrative-frame mechanism either (open item 1).

**F10 — the DLCI range.** Auto-assign is −1, the absolute minimum is 16, the user maximum is 4096
and auto-assignment starts at 16; an out-of-range configured value is logged and auto-assigned.
4096 exceeds the 10-bit field because the reference's field widths charge size but do not bound
values. Ours do bound values — deviation FR-D1.

**F11 — the FSM shapes.** The access model is init → idle with idle looping back through
to-application, enqueue, timer-reset and to-network branches; the switch model is init → idle with
translation, marking and discarding in the arrival branch. The access model only *records*
BECN/FECN/DE; it never throttles on a received BECN. This module does the same, which is why
`tests/test_congestion.cpp` asserts the receiving FRAD offers exactly as many frames after
receiving BECN as its script asked for.

**F12 — padding.** The reference computes a padding byte count for 2-octet alignment but the PAD
field is unconditionally 8 bits of the charged size, so the overhead is a constant 72 bits whatever
the alignment calculation says.

**F13 — the maximum payload** is the maximum frame size in bits minus the empty frame's size, and
that empty-frame size is measured at run time rather than written down — it is 72.

**F14 — the reference segments, and this module does not.** `Maximum Frame Size` is an attribute
of the access device in octets; its **default is 4032**, a value below **262** ends the simulation
(a Frame Relay network has to carry at least a 262-octet frame) and a value above 4096 only warns
that a 16-bit FCS is weak there. A higher-layer packet larger than the maximum payload is **not**
refused: the FRAD puts it in a segmentation buffer, cuts it into maximum-payload pieces, sends
each in its own frame, and the receiving FRAD reassembles them out of a reassembly buffer before
handing the packet up. An earlier version of this document asserted the opposite; deviation FR-D4
says what this module does instead and what it costs.

**F15 — the per-PVC residual error rate is written on every policed frame.** The reference's
conformance test calls one statistics update per frame it tested, which increments a total and (on
a failure) a dropped count and writes `dropped / total` every time. So the series has one sample
per *tested* frame, not one per drop, and a frame refused before the test — an oversize payload —
is in neither the numerator nor the denominator. The zero-CIR path does not call it at all, so a
zero-CIR PVC's series stays empty.

**F16 — the network-wide residual error rate is `1 - (sent - destroyed) / sent`** over one
accumulator shared by every FRAD and every switch, and it is written **when a FRAD receives a
frame**, not when anything is dropped. This module's formula is the same; its accumulator is
per module (FR-D3) and its write points are the drops (FR-D8).

**F17 — the per-connection statistic limit is 1024.** Per-PVC statistics are registered and
written only for connection indices below that.

---

## 6. Statistics

The names and semantics are the reference's, because the validation harness compares them. They
are listed in `stat_name` in `stats.hpp` and `tests/test_registration.cpp` checks that the registry
publishes exactly these 35 and nothing invented.

Per-PVC, local, dimensioned by PVC index (17):

| Name | Written |
|---|---|
| `Frame Relay PVC.Delay (sec)` | per received frame |
| `Frame Relay PVC.Delay Variance` | per received frame (Welford) |
| `Frame Relay PVC.Load (bits)`, `.Load (bits/sec)`, `.Load (packets)`, `.Load (packets/sec)` | on handing a frame **to** the network |
| `Frame Relay PVC.Throughput (bits)`, `.Throughput (bits/sec)`, `.Throughput (packets)`, `.Throughput (packets/sec)` | on receiving a frame **from** the network |
| `Frame Relay PVC.Outbound Utilization` | paired with Load; `100 * bits / CIR` (line rate if zero-CIR) |
| `Frame Relay PVC.Inbound Utilization` | paired with Throughput; same formula |
| `Frame Relay PVC.BECN Status`, `.FECN Status`, `.DE Status` | 0/1 per received frame |
| `Frame Relay PVC.Residual Error Rate` | this PVC's dropped/tested, once per frame the policer tested (fact F15); empty for a zero-CIR PVC |
| `Frame Relay PVC.Bit Usage Counter` | the value the closing interval reached |

Global (12): `Frame Relay.Delay (sec)`, `.Delay Variance`, `.Load (bits|bits/sec|packets|
packets/sec)`, `.Throughput (bits|bits/sec|packets|packets/sec)`, `.Network Congestion Status`,
`.Residual Error Rate`.

Cloud, local (6): `Frame Relay Cloud.Packet Latency (sec)`, `.Traffic Dropped (packets/sec)`,
`.Traffic Received (bits/sec)`, `.Traffic Forwarded (bits/sec)`,
`.Traffic Received (packets/sec)`, `.Traffic Forwarded (packets/sec)`.

The **local** rate forms (`... (bits/sec)`, `... (packets/sec)`) and the two utilizations are
**square waves as wide as the frame's own transmission time**, which is what the reference writes
and what a "/sec" capture integrates correctly: on the send side the value at the instant the
frame is handed to the line and a zero when its last bit leaves; on the receive side the value at
the instant its first bit arrived and a zero now. The **global** rate forms are instantaneous
spikes instead — a value and a zero at the same instant — which is also what the reference does
with them, deliberately, so that a sample never lands in a closed collection bucket.

`Outbound Utilization` and `Inbound Utilization` carry `100 * frame bits / drate`, a
**percentage**, where `drate` is the PVC's CIR when it is policed and the port's line rate when it
is zero-CIR. `tests/test_policing.cpp` and `tests/test_review_fidelity.cpp` assert both shapes and
the percentage directly.

**Because the reference has no drop, tag or notification counts, the counts the tests assert are
module counters, not statistics**: `PolicerCounters`, `AccessPvcCounters` and `SwitchCounters`,
reachable from `FrAccess::counters`, `FrAccess::policer_counters` and `FrSwitch::counters`. They
exist for the tests and for debugging. Adding them as statistics would have put names into the
output that the reference does not have, which would break the comparison the names exist for.

---

## 7. Measured numbers

Every figure here came out of a run of this branch's tests; nothing is estimated.

| Figure | Value | Measured by |
|---|---|---|
| Frame overhead, NLPID | 72 bits | `static_assert` in `constants.hpp`; `tests/test_encap.cpp` |
| Frame overhead, SNAP | 112 bits | as above |
| Address codec agreement | 1024 DLCIs × 16 bit combinations | `tests/test_address.cpp` |
| Policing split, 200 kbit/s into CIR 64 kbit/s, Bc 6400, Be 3200, 100 frames of 1000 bits over five intervals | 30 conforming, 15 tagged, 55 discarded; 45 000 bits forwarded, 55 000 discarded | `tests/test_policing.cpp` |
| Forwarded bits per interval under the above | 9000 = Bc + Be − 600 | as above |
| First-interval allowance | 6 conforming, 3 tagged, 3 discarded from a 12-frame burst at t = 0 | as above |
| Hard interval boundary | 7 frames at 0.099 s and 7 at 0.101 s with Bc 6400, Be 0 → 12 through, 2 dropped | as above |
| No refund of discarded bits | a 72-bit frame is still discarded after the counter reaches 3200 against Bc 2000 | as above |
| Shaping drain, 30 frames of 125 bytes, auto increment 800 bytes/interval | last frame delivered between 0.4 s and 0.7 s against a burst that ended at 0.145 s | as above |
| Bounded shaping queue of 4 against a 20-frame burst | 4 sent, 16 refused, 0 policed | as above |
| Three-hop PVC with per-hop translation 16 → 100 → 777 | arrives as 777; delay = three 8072-bit T1 serialisations + 1 + 2 + 3 ms, exact to the picosecond | `tests/test_switching.cpp` |
| IP over FR frame size | 4000 payload + 160 IP + 72 FR = 4232 bits | `tests/test_ip_over_fr.cpp` |
| Largest payload at the default `Maximum Frame Size` of 4032 octets | 32 184 bits; one bit more is refused and counted | `tests/test_review_fidelity.cpp` |
| Per-PVC `Residual Error Rate`, 20 frames offered into Bc 6400 / Be 3200 | 20 samples, rising from 0 to 11/20; an oversize payload is in neither term | `tests/test_policing.cpp`, `tests/test_review_fidelity.cpp` |
| Discard ladder, buffer 10 000 bits, 1000-bit frames, 13 offered | 3 refused at 9000 bits, 10 queued, 3 marked DE by the network; the 13th is accepted at 8000 bits, which hysteresis would have refused | `tests/test_review_fidelity.cpp` |
| Zero-CIR PVC with traffic shaping configured | 20 offered, 20 sent, all DE, none queued for ever | `tests/test_review_fidelity.cpp` |
| PVC delay with the source 4 ms above its FRAD | 4 ms + two 1000-bit T1 serialisations, exact to the picosecond | `tests/test_review_fidelity.cpp` |
| `Outbound Utilization` of a 1000-bit frame on a 64 kbit/s CIR | 1.5625 %, as a wave 647 668 ps wide | `tests/test_policing.cpp` |
| `Inbound Utilization` of a 1000-bit frame arriving on a T1 | 100 * 1000 / 1 544 000 %, on the span the frame occupied | `tests/test_review_fidelity.cpp` |
| IP over FR delay | two T1 serialisations of 4232 bits + two 1 ms propagations, exact to the picosecond | as above |
| Policing of IP traffic, CIR 64 kbit/s, Bc 8464, Be 0, six 4232-bit datagrams in one interval | 2 conforming, 4 discarded; 2 delivered to the far IP layer | as above |
| Determinism | bit-identical digest of every statistic sample, scalar, global series and log line for (partitions, threads) ∈ {1,2,4} × {1,4}, on a 4-FRAD / 3-switch network with a DS0 bottleneck, a policed PVC above CIR, a zero-CIR PVC and a shaped PVC | `tests/test_determinism.cpp` |
| Module test suite | 80 cases, 115 899 assertions, all passing | `netlab_framerelay_tests` |

The whole repository's test suite, from this branch, with ASan and UBSan on (the default):

```
GCC    100% tests passed, 0 tests failed out of 30   Total Test time (real) = 2393.71 sec
Clang  100% tests passed, 0 tests failed out of 30   Total Test time (real) = 1697.52 sec
```

Both from build directories configured and built from scratch on this branch. The wall times are
not comparable with anything: this machine runs several builds at once and its load average was
between 13 and 64 while these ran. One earlier GCC run of the same 30 tests reported
`netlab_validate_case_eth_coax_collisions` as a **timeout at 2400.27 s** against that test's
2400 s ctest limit, and the run recorded above passed the same test at 2393.69 s. Nothing in this
module touches `sim/modules/validate`, and the Clang runs passed it at 1697 s and 2327 s — but
that case is within a second of its limit under load, which is worth someone's attention and is
not this module's to fix.

The module's own suite was also run with Catch2's `--order rand` under three different seeds: the
same 80 cases and the same 115 899 assertions pass every time, so no case depends on another's
state or on a seed.


Both builds are warning-free under `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror`.
A thread-sanitizer build (`-DNETLAB_SANITIZE=OFF -DNETLAB_TSAN=ON`, GCC) builds the module warning-free
and runs the whole module suite - including the determinism test's four-thread runs - with **no
ThreadSanitizer report of any kind**. That closes what was
open item 9.

A clean-room self-check compared every file of the module and this document against every file of
the reference's Frame Relay directory and its `frms_*` headers, as n-grams of alphanumeric tokens
with comments and string literals included (44 266 tokens here against 135 476 distinct reference
8-grams). **Five** 8-grams are shared, **two** 10-grams, and **no** 12-gram:

* `stop discarding all frames stop discarding de frames` — two consecutive attribute names in a
  list. Attribute names are facts and are meant to match.
* four overlapping 8-grams inside `fr_switch`'s `state_vars` list, which names the reference's
  three per-subqueue status flags with their C declarations. `state_vars` carries the reference's
  state-variable declarations in every FSM module of this repository (`ip`, `ospf`, `bgp`,
  `eigrp`, `rip`, `ethernet` all do the same), so this is the house convention rather than
  something this module introduced — but it is the one place in the diff where a reference
  *declaration* rather than a *fact* is reproduced, and whoever owns that convention should
  decide whether it stays.

The module adds no `op_*` or `OPC_*` name of its own: every one it uses is already defined by
`netlab::process`'s KP compatibility layer.

---

## 8. Deviations from the reference

* **FR-D1 — the DLCI is an unsigned 10-bit field, range 16..1007 for user PVCs.** The reference
  declares it signed with a default of −1 and accepts configured values up to 4096, because its
  field widths charge size without bounding values. This repository's `packet::Record` enforces a
  declared width, so a DLCI outside 0..1023 is refused at the point of setting rather than
  silently truncated. `kDlciAutoAssign = -1` still exists as a configuration value; it never
  reaches a frame.
* **FR-D2 — SNAP encapsulation (RFC 2427 §7) is ours.** The reference has no SNAP fields at all.
  `Encapsulation::Snap` adds 24 bits of OUI and 16 of PID, giving 112 bits of overhead, and is off
  by default so that a model configured like the reference's behaves like the reference's.
* **FR-D3 — the residual error rate is per module, not network-wide.** The reference keeps one
  global sent/destroyed pair for the whole network. A counter shared across partitions would make
  sample values depend on the interleaving, which `sim/CONTRACT.md` forbids, so each module writes
  its own running ratio. Per-PVC rates are identical to the reference's; the global series differs
  whenever more than one module drops frames.
* **FR-D4 — no segmentation.** A payload that will not fit in `Maximum Frame Size` is refused and
  counted (`frames_oversize`), not fragmented. **The reference does fragment** — it holds a
  segmentation buffer per connection, cuts an oversize packet into maximum-payload pieces and
  reassembles them at the far end (fact F14) — so this is a real behavioural gap, not a
  configuration the reference also refuses. An earlier version of this document claimed the
  reference does not fragment; that was wrong. What it costs: a model whose higher layer offers
  packets larger than `8 * Maximum Frame Size - 72` bits loses them here and would see them
  delivered, in several frames and with a larger total charged size and a later delivery time,
  there. `Maximum Frame Size` now defaults to the reference's own 4032 octets, so the limit is
  32 184 payload bits before anything is refused. Open item 11.
* **FR-D5 — `Frame Relay.Network Congestion Status` is written only on change.** The reference
  writes it per arriving frame. Writing it on change keeps the series meaningful at high load and
  is what `tests/test_congestion.cpp` asserts; a validation comparison against the reference's
  sample stream for this one statistic will differ in sample count, not in value.
* **FR-D6 — there is no destination-to-DLCI resolution.** See open item 2.
* **FR-D7 — a frame offered at exactly a Tc boundary lands in the interval that is opening, not
  the one that is closing.** The reference runs either a Tc timer *or* the lazy
  timer-efficiency path, never both, and the lazy path tests `now > boundary` strictly, so a
  frame on the boundary is counted against the interval that is ending. This module runs the
  timer and keeps the lazy path as a backstop, and the lazy path tests `now >= boundary`. When
  the timer is delivered first — which is what happens in every network this module's own tests
  build — the two agree; when the frame is delivered first, this module puts its bits in the new
  interval and the reference would have put them in the old one. One frame per boundary, and
  only for a frame that falls on a boundary exactly. Open item 12.
* **FR-D8 — `Frame Relay.Residual Error Rate` is written on a drop, not on a reception.** The
  reference writes the network-wide series when a FRAD receives a frame (fact F16), so its sample
  times are receptions and its last sample is the final ratio. This module writes a sample
  whenever its own destroyed count changes. The formula and the counters are the same; the sample
  stream is not. Open item 4 covers the other half of this (the accumulator being per module).
* **FR-D9 — `VC Queue Size` 0 means unbounded here.** The reference applies the configured bound
  unconditionally, so a size of 0 there refuses every frame. Ours treats 0 as "no bound", which
  is what the builder's defaults produce; a model that wants the reference's behaviour has to
  state a bound.

## 9. What is not implemented

Plainly, so that nobody has to discover it from a failing run:

* **No signalling of any kind.** No LMI (the reference has none either — F9), and also none of the
  reference's own in-band administrative-frame mechanism that builds switching tables at run time.
  Every PVC and every switching-table row comes from the model.
* **No destination-to-DLCI resolution.** No Inverse ARP, no next-hop map. A frame's PVC comes from
  the `fr_req` ICI (`pvc index`, or `dlci`) if the higher layer installs one, and otherwise from
  PVC 0; an index or a DLCI the module does not have is destroyed and counted in
  `frames_without_pvc` rather than falling back to PVC 0. IP does not install such an ICI, so
  **IP over Frame Relay works with one PVC per access module** — which is what
  `tests/test_ip_over_fr.cpp` builds. A hub-and-spoke FR cloud with several PVCs on one router
  port needs a mapping this module does not have.
* **No CLI run factory.** Both process models are registered with their attribute interfaces,
  statistics and FSM JSON, so `netlab info` lists them and a model file can name them, but neither
  carries a `netmodel::ProcessFactory`: the adapter that hosts an FSM `process::ProcessorModule`
  inside a `netmodel::ProcessBehaviour` does not exist in the repository yet (see
  `sim/docs/cli.md`). `netlab verify` reports this and `netlab run` refuses to run them.
  `tests/test_registration.cpp` asserts the absence, so that nobody has to wonder whether it is a
  bug.
* **No cloud node model.** The cloud statistics exist and are written by `fr_switch`, but there is
  no single-node "FR cloud" abstraction that hides a mesh of switches behind one object.
* **No SVCs.** PVCs only.
* **No ATM interworking** (FRF.5/FRF.8), no FRF.12 fragmentation, no FRF.3 multiprotocol beyond
  the NLPID/SNAP choice above.
* **No background utilization** on the links, so a PVC's reported utilization is only this
  simulation's own traffic.
* **No error insertion.** The FCS field is charged but never computed or checked; nothing corrupts
  a frame, so the residual error rate only ever reflects deliberate discards.
* **The port's line rate is an attribute of the module, not a property of the attached link.**
  `fr_access` and `fr_switch` serialise out of a port at `Port Configuration`'s `data rate` for
  that port, falling back to `default data rate` (T1). The reference reads the rate off the
  transmitter channel of the link that is actually attached. So a model that links two nodes with
  an `FR_DS0` link and leaves the module attributes alone still serialises at 1.544 Mbit/s —
  silently, with no warning. `Builder::link` does not set the rate either. Every test in this
  module that cares sets the rate by hand. Open item 13.
* **The `udp` module is not in the IP-over-FR path.** `tests/test_ip_over_fr.cpp` uses the `ip`
  module's own transport stub above `ip_encap`, which exercises the whole IP layer but not UDP's
  header or port machinery.

## 10. Open items

1. **The administrative-frame PVC setup.** The reference builds its switching tables at run time
   from in-band frames carrying FRAD names, stream identifiers and application names. This module
   takes the tables from the model instead. Implementing the run-time mechanism would change what a
   model file has to say, so it is a design decision, not a gap to fill quietly.
2. **Destination-to-DLCI resolution**, so that IP over Frame Relay works with more than one PVC per
   access module. The honest options are a configured next-hop-to-PVC table on the access module
   (which needs the next hop in an ICI that `ip` does not currently install for a Frame Relay
   interface), or a small FR interface process between `ip` and `fr_access`.
3. **The CLI run factory** — shared with every other protocol module on this branch, and blocked on
   the process-to-netmodel adapter rather than on anything here.
4. **`Frame Relay.Residual Error Rate` as a network-wide series** (FR-D3), if the validation
   harness turns out to compare it. It needs a deterministic cross-partition accumulator in the
   kernel, which does not exist.
5. **A cloud node model**, with the cloud statistics attached to it rather than to each switch.
6. **Background utilization** on FR links, which the reference supports and which changes reported
   utilization and delay.
7. **Confirming the switch's service discipline against the reference** when several subqueues are
   ready at the same instant. This module serves each port independently at the port rate; the
   reference's ordering across simultaneous ports was not established, and no test here can tell
   the difference because no test offers two ports' frames at exactly the same picosecond.
8. **SVCs, ATM interworking and FRF.12**, none of which this module models at all.
9. ~~**A thread-sanitizer run.**~~ Done — see section 7. The module suite runs clean under TSAN,
   four-thread determinism runs included, with no report of any kind.
10. **`sim/HANDOFF.md` has not been updated** with this module. It is a shared file and other
    branches were being written at the same time; whoever integrates this branch should add the
    line rather than resolve a conflict over it.
11. **Segmentation and reassembly** (FR-D4). The reference cuts an oversize higher-layer packet
    into maximum-payload pieces and reassembles them at the far end; this module refuses the
    packet. Implementing it needs a segment/reassembly pair the `packet` module does not have
    (nothing like OPNET's SAR buffers exists here), a way to mark a frame's payload as a segment,
    and a reassembly timeout policy — which is a design decision, not a patch.
12. **The exact-boundary rule for the measurement interval** (FR-D7). Making it match the
    reference exactly means choosing which of its two mutually exclusive modes to reproduce: the
    Tc timer, where the answer depends on interrupt order, or the lazy path, where the comparison
    is strict and there is no timer at all. The honest fix is to drop one of the two paths, and
    which one to drop depends on what the validation harness compares.
13. **The port line rate comes from the module's own attribute, not from the attached link.**
    A model that configures only the link rate serialises at `default data rate`. Fixing it needs
    the module to be able to see the rate of the link on a given stream, which `netlab::process`
    does not expose today.
14. **The switch's `Buffer Capacity (for each subqueue)` is used twice**: as the capacity the six
    fractions are taken of, and - because `Builder::attach_switch` passes it as the module's
    `bit_capacity` - as the subqueue's own hard limit. The two uses cannot disagree while
    `Start discarding all frames` is below 1.0, because the ladder refuses a frame before the
    buffer can reach the limit. With the threshold configured at 1.0 the subqueue refuses the
    frame instead, which this module counts as `dropped_queue_refused` rather than as
    `dropped_buffer_full`. The reference does the same thing: the attribute is documented as a
    ceiling no one subqueue's stored bits may pass, the module sets every subqueue's capacity from
    it, **and** the six fractions are taken of it. Its
    decision function opens with a separate exactly-`== buffer_capacity` branch for the full case
    and bounds its discard-all branch above by `< buffer_capacity`, which only makes sense if
    occupancy can equal the capacity — so this double use is the reference's design, not a
    shortcut here. Settled; this item can be closed.
15. **The access module's `Load` statistics and `frames_sent` count a frame at the moment it is
    handed to the port's buffer**, so a run that ends with frames still queued reports them as
    load that was offered but never serialised. That is what the reference does too (its load
    update is in the send path), so it is recorded here rather than changed.
16. **F8 is unverified** (section 5). Nothing in the module depends on it, but the fact as written
    could not be reproduced and should be either re-checked on the VM or struck.
17. **`state_vars` reproduces reference declarations** (section 7). Four of the five shared
    8-grams are inside one `state_vars` list. Every FSM module in this tree writes `state_vars`
    the same way, so this is a house convention and not something this module invented — but it
    is a convention worth a deliberate decision rather than inheritance, and that decision is
    not this module's to make.
