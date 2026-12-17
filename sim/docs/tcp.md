# tcp module (netlab::tcp) — implementation notes

> **Known disagreements with the reference live in [`reference-findings.md`](reference-findings.md).**
> That register is the list this document defers to: an entry there is open until a pull request
> closes it, and a machine-checked test keeps the declared count honest. Anything this document
> says that the register contradicts, the register wins.

Library `netlab_tcp`. Depends on `core`, `kernel`, `packet`, `netaddr`, `process`, `results`.
The behaviour this module implements is specified in `sim/docs/spec-tcp.md` (OPNET Modeler 14.5
`tcp_manager_v3` / `tcp_conn_v3`); that document is the contract and carries the corrections the
implementation found, marked `(port)`. This file records how the module is put together, what it
deliberately leaves out, and where it differs from the reference.

## Shape

Everything is a process model on `netlab::process`, driven by the `op_*` KP layer — no code path
talks to the kernel directly.

| file | contents |
|---|---|
| `include/netlab/tcp/constants.hpp` | the model's vocabulary: command codes, status indications, internal event codes, header flags, option/ECN bit masks, attribute enumerations, numeric constants |
| `params.hpp/.cpp` | the `TCP Parameters` compound: typed defaults, the per-row symbol maps, the 15 node presets with their override counts, the flavour derivation, `apply_tcp_attr` |
| `formats.hpp/.cpp` | packet format `tcp_seg_v2` and the ICI formats of §9; `SegFields` (the header as a value), the per-option size accounting, the application-packet chain, and the conversion to `netaddr::TcpHeader` for RFC wire encoding |
| `seq.hpp` | 32-bit sequence arithmetic (`a < b` iff `0 < b - a < 2^31`) |
| `tcb.hpp` | the TCB, the node-wide shared structure (parameters, node statistics, next port, node-failed flag), the event record and the child's parent memory |
| `api.hpp/.cpp` | `netlab::tcp::TcpApi`: the application side of §9.1 (forced command interrupts with the command ICI installed, forced packet send for SEND, ports from the manager's next-available-port) |
| `manager.hpp/.cpp` | `tcp_manager_v3`: 9 states, TCB list and dispatch table, connection ids, ephemeral ports, the four TCB lookups, command handling, segment demultiplexing, RSTs for unmatched segments, node and per-connection statistics |
| `conn.hpp/.cpp` | `tcp_conn_v3`: the 12-state RFC 793 machine with the model's state names and the reference's 35 arcs (`CLOSED` is terminal and declares none, as in the reference), plus the whole data path |
| `tcp.hpp/.cpp` | `register_tcp(Network&)`: formats plus both process models |

`register_tcp` shares two formats with the rest of the stack rather than owning them:
`inet_encap_req` and `inet_encap_ind`, the ICIs between a transport and `ip_encap`. The `udp`
module declares them too, because neither transport may depend on the other, and both declarations
are the reference's own field lists read off `ip/inet_encap_req.ic.m` and `ip/inet_encap_ind.ic.m`:
thirteen fields each, in the reference's order, with the two addresses and `interface_received`
carried as the canonical text of an address of either family (`structure`, `InetT_Address`, in the
reference) and `RSVP Packet Route Info` as an opaque handle. They are registered with
`FormatRegistry::add_shared`, which refuses a declaration that differs from one already registered;
`netlab_format_agreement_tests` holds every module's declarations to the same rule.

**Corrected on 2026-12-17.** Until then this module declared those two formats itself, with six
fields and 32-bit unsigned addresses, plus a `protocol` field the reference does not have and
nothing here ever wrote — and `register_tcp` yielded silently to whatever was registered first.
In a stack with both transports the loser of that race wrote addresses into fields the registered
format did not have; `set_*` returned an error that the call site discarded, and the reader then
read a field that had never been set. The destination address was lost in **both** registration
orders, which is why `sim/modules/bgp/tests/bgpnet.hpp` had to relay segments itself instead of
using the real `ip` module. Measured before and after: with the thirteen-field declaration an
address written here is read back by `ip_encap`'s own reader in either order.

## What is implemented

The send store (application packets with their sequence ranges), the reassembly buffer with the
out-of-order list, window management including scaling, Nagle (RFC and per-send), both
silly-window rules, the delayed-ACK grid and the segment/clock scheme, the Jacobson RTT estimator
with timer granularity, Karn and the timestamp (echo-based) variant, the retransmission timer with
attempt- and interval-based limits, the max-retransmission RST, Basic/Tahoe/Reno/New Reno
congestion control, the SACK scoreboard with hole retransmission and the Fall-Floyd pipe
accounting, ECN negotiation and reaction, the persist timer, MSS negotiation and auto-assignment,
PUSH/urgent, the close paths including TIME_WAIT with its restart, passive reset, and every
statistic of §10.1/§10.2.

## Deviations and gaps

Items 1-13 are also in spec-tcp.md §15 "Open points"; 14 and 15, the two differences the
`tcp-transfer` validation case left open, were added to that list on 2026-12-10 (they had been
written here only, although this heading claimed otherwise). Item 16 is not an open point - it is
fixed here and is a deviation of the *reference model* from the RFCs that we follow deliberately,
so it is in spec-tcp.md §13 "Known OPNET simplifications and deviations from the RFCs" instead.
Nothing below this heading is outside the list: a numbered item that ends up under a later
heading is an item a reader of the list never sees, which is how 15 went unnoticed in §15.

1. `tcp_conn_tao_v3` (T/TCP, §6) is not ported. `Acceleration.Accelerated Open = Enabled` logs a
   diagnostic and uses `tcp_conn_v3`.
2. TPAL and the UDP module (§12) belong to the `apps` / `udp` modules. This module exposes the
   TCP API of §9.1 (`TcpApi`), which is what a TPAL interface child would use; the test
   application in `tests/test_helpers.*` plays that role, together with a minimal IP relay that
   carries segments between nodes and can drop or CE-mark them on a script.
3. IPv4 only: `inet_support` and `routing instance` travel in the ICIs but IPv6 addresses and VRF
   lookups are not implemented.
4. MSS auto-assignment reads the node attribute `first interface mtu` (1500 if absent) instead of
   asking an IP module, which does not exist yet.
5. `Connection Information = Print` writes the connection table to the network log rather than to
   stdout, and the end-of-run "low receive window" diagnostics are logged the same way.
6. The per-connection statistic annotation names the peer by its dotted address; the reference
   resolves the address to a node name through its address map.
7. Our FSM engine refuses a re-entrant invocation. The model does not need one (status
   indications are scheduled, not forced), but an application must issue a follow-up command
   from its own event rather than from inside an indication.
8. `tcp_seg_v2` carries an extra `set_options` mask and the application packets travel in a
   `tcp_data_v1` chain; both are invisible on the wire (spec §8.1).
9. Reassembly and the send store work in whole application packets: a packet is attached to the
   segment that carries its **last** byte, so a retransmission is clipped at packet granularity
   (every packet ending at or below the old RCV.NXT is dropped). The reference clips at byte
   granularity through a scratch buffer; the delivered byte stream is the same.
10. `tcp_scoreboard_update_newack`'s `pipe -= acked + (last_retran_end - old SND.UNA)` branch is
   guarded here with `old SND.UNA < last_retran_end`, so a stale `last_retran_end` cannot subtract
   a wrapped sequence difference, and `pipe` is clamped at 0 after every update. The reference does
   neither and lets `pipe` go negative until the next recovery re-initialises it; all use sites
   treat a negative pipe as 0, so the two agree.
11. `backoff_` is kept because the reference keeps it, and like the reference never reads it: a
   backed-off `current_rto` stays in use until the next round-trip sample replaces it
   (RFC 6298 §5.7), which is also why `Karn's Algorithm` has no observable effect here - its
   RTO-skip branch is unreachable, since every retransmission path abandons the running
   measurement and the next one is timed from the first byte the retransmission did not cover
   (spec §5.5, test T-13).
12. Receiving CWR toggles the "send ECE" bit, as the reference does, rather than clearing it. The
   two only differ for a CWR that arrives while the bit is already clear, which cannot happen:
   the ECN processing sits inside the ACK test, so a redundant CWR segment is rejected by the
   sequence test first. The test pins the observable half (the first CWR stops the ECE echo).
13. `OPEN_ACTIVE` on an existing connection id does not reach the arc LISTEN -> SYN_SENT: the
   manager creates a fresh connection process for it, exactly as the reference does, so of the two
   arcs that leave LISTEN for SYN_SENT only the `SEND` one is reachable. Both are nevertheless
   correct: the SYN is built from the configured ISS, and a missing remote address or port turns
   the event into ABORT_NO_RST before anything is sent.
14. **`TCP Connection.Congestion Window Size (bytes)` is written one extra time, at connection
   establishment.** Found by the `tcp-transfer` validation case on 2026-12-10. It was the first
   of the four differences that case has produced so far (the others are 15, 16 and the
   write-count table below), and the sentence that used to stand here - "it is the ONLY
   difference that case found in the whole TCP send path" - was false when it was written: the
   case compared the sequence-number series by `count` alone, and issue 16 was sitting inside
   that series unseen. Our model writes the statistic when the connection reaches ESTABLISHED,
   with the initial window (`2 * MSS` = 2920 bytes in that case); the reference writes it only
   when the window CHANGES, so its series starts at the first acknowledgement, with 4380. Over
   that case's run the series are otherwise identical - 208 samples on their side, the same 208
   values on ours preceded by one more - so:

   | reduction of the cwnd series | reference | ours | compared? |
   |---|---|---|---|
   | `max` | 70622 | 70622 | yes, passes exactly |
   | `count` | 208 | 209 | **no** - this difference, and nothing else |
   | `sum` | 12747471 | 12750391 (= theirs + 2920) | no |
   | `mean` | 61285.918269230766 (n = 208) | 61006.65550239234 (n = 209) | no |

   Quantified: a `count` of the series is high by exactly 1 and a `mean` is pulled towards the
   initial window by `(cwnd_0 - mean) / n` = `(2920 - 61285.918269230766) / 209` = **-279.26
   bytes, -0.456 %**. `max`, `min` and `last` are unaffected, which is why the case compares
   `max` and says so. (An earlier version of this table published the reference mean as
   `60702.242857142854`, which is the sum of the 208 samples divided by 210 - the sample count
   plus the converter's `0 Undefined` and `Vector end` rows. No reduction in this project
   produces that number: `reduce()` counts samples. The reference's own summary export says
   61285.918269230766, and so does our reduction of their staged series.) It is left
   unfixed on purpose: writing a statistic at a state transition is a defensible reading of the
   same model and the fix is one line, but it is a change to the `tcp` module's observable output
   and belongs with its own test rather than in a validation branch. The smallest reproducing
   scenario is the case itself with `file_bytes` cut to one segment: open a connection, send
   1460 bytes, and count the samples of that statistic on the sender - 2 here, 1 there.

   **Two more statistics are written a different number of times, and they are NOT the same
   shape as this one.** This issue is +1 write on our side; these are hundreds of writes fewer,
   with the peak still exact. MEASURED on 2026-12-10 over **all ten seeds of both sides** (theirs
   from the per-seed `-vector_header` summaries, ours from the ten run directories; every seed
   gives the same numbers on both sides):

   | statistic | reference writes | our writes | difference | peak |
   |---|---|---|---|---|
   | `TCP Connection.Flight Size (bytes)`, server | 871 | 609 | **-262** | 64240 on both sides, exactly |
   | `TCP Connection.Flight Size (bytes)`, client | 482 | 3 | **-479** | 512 on both sides, exactly |
   | `TCP.Segment Delay (sec)`, global | 616 | 617 | **+1** | 0.505088 s on both sides (theirs prints 0.50508800000001219, their double clock) |

   So the peak amount of unacknowledged data - the quantity that says whether the send window
   behaves the same - agrees exactly on both connections, and only the write frequency differs.
   But -262 and -479 are not "one extra write at establishment", and the cause is in the write
   POINTS rather than in the quantity. Ours are four: an acknowledgement that advances SND.UNA, a
   segment with data going out, a retransmission, and a duplicate-acknowledgement event. The
   reference has those and two more - the end of each of its two send-buffer processing
   procedures, and its send-delay recording procedure - and those fire whether or not a segment
   was actually produced. That is why the gap is largest on the CLIENT: the client sends 212
   segments of which only one carries data, but it RECEIVES 401 data segments, and each reception
   takes it through send processing that writes the statistic on their side and nothing on ours.
   The value written is the same definition on both sides (SND.MAX - SND.UNA), which is why the
   peak agrees exactly. Our global `TCP.Segment Delay` count equals the 405 + 212 segments the
   two sides sent, so ours is the per-segment definition exactly; theirs is one fewer and which
   segment it drops is not known from a summary export. None of them is in the comparison: a captured reference entry needs a
   sample series and these three were only ever exported as summaries, which is one conversion
   per seed away and the cheapest addition the next capture of this case could make. Their
   write-count differences are then the finding, not a surprise.

   The lesson the coax case left behind applies again and is why all of this was found at all: a
   statistic's *shape* has to be compared on the series, not on a reduction. Issue 16 below is
   the same lesson paid for twice - the *shape* of the sequence-number series was compared by
   hand on two samples out of 405 and the series disagreed in the 405th.

15. **The client takes one more round-trip-time measurement than the reference does, on the
   acknowledgement of its own FIN, and that measurement is zero.** Found by the `tcp-transfer`
   case on 2026-12-10, in a statistic the case does not compare. Of the four differences that
   case has produced it is the one with the widest consequences outside it, because the RTO moves
   with it.

   Measured, and seed-independent on **all ten seeds of both sides** (theirs from the per-seed
   `-vector_header` summaries, ours from the ten run directories, where every one of the ten gives
   exactly `0.4375, 0.3828125`):

   | `TCP Connection.Segment Round Trip Time (sec)` | reference | ours |
   |---|---|---|
   | at the **server** (the bulk sender) | 16 samples, mean 0.32819923635911075 | 16 samples, mean 0.32819923635911075 |
   | at the **client** | **1** sample, 0.4375 | **2** samples, 0.4375 then 0.3828125 |

   The server's sixteen agree to all seventeen printed digits, so this is not a difference in the
   estimator, in its sampling policy for data segments, or in the slow-timer rounding. It is
   specific to the client, and the extra sample is written at t = 6.6807440 s - the instant the
   server acknowledges the client's FIN, which is the only segment the client sends after its
   512-byte request.

   Its value says what it is. `rtt_update` in `src/conn.cpp` takes the elapsed time with the slow
   timer's granularity (`Timer Granularity` 0.5 s here), so `ticks = 0` for a FIN acknowledged
   50.752 ms after it was sent, and the sample fed into the estimator is `0 * 0.5 = 0`. Then
   `srtt += rtt_gain * (0 - srtt)` is `0.4375 * (1 - 0.125) = 0.3828125` exactly, which is the
   number observed. So the smoothed estimate - and the RTO derived from it - is dragged down by
   the full estimator gain by a measurement of zero. The reference arms no measurement there.

   What it can and cannot cost. In this case: nothing compared. It happens on the client, after
   the client's last segment, on a connection that is closing; the eight compared numbers are all
   bytes, segments, sequence numbers, the congestion window and two times, and none of them is
   downstream of it.
   In general it is a defect worth fixing: any acknowledgement that arrives inside one timer tick
   of the segment it covers yields a zero sample, so a low-RTT connection would see its SRTT and
   RTO pulled towards zero rather than towards the true RTT - the floor at `Minimum RTO` is what
   stops that becoming a spurious retransmission here. Whether the reference clamps the sample to
   one tick instead of zero, or simply does not measure a FIN, cannot be told from the client's
   single sample, and that is the open question: it needs a scenario where a DATA segment is
   acknowledged inside one tick. This case cannot produce one, because its round trip is 50 ms
   against a 500 ms tick but every data segment of it is acknowledged a whole number of ticks
   later by the time the queue has built.

   Smallest reproducing scenario: the case with `file_bytes` cut to one segment. The client opens,
   sends the request, receives one segment and the marker, and closes - and the client's
   `Segment Round Trip Time` series has 2 samples, the second being 0.875 times the first.

   Left unfixed here for the same reason as issue 14: it is a change to the `tcp` module's own
   behaviour (not just its statistics - the RTO moves) and it belongs with its own test, in that
   module, rather than in a validation branch.

16. **A pure acknowledgement offered one past an unacknowledged FIN goes out as that FIN again,
   which is what the reference does and NOT what the RFCs prescribe.** Found by the independent
   review of the `tcp-transfer` case on 2026-12-10, inside a statistic the case already compared
   - which is why it is worth stating how it hid. **FIXED** in the `tcp` module (the behaviour is
   now the reference's); this entry records the deviation from the RFCs that the fix takes on, and
   it is a deviation we keep on purpose, because parity with the reference model is this project's
   goal. Both answers, stated separately, because they differ:

   * **What the reference model does.** Its sequence-space accounting is the RFC's: the FIN
     occupies one sequence number, and after sending it SND.NXT is the FIN's sequence number plus
     one (its segment-send procedure lengthens the segment by one for the FIN and hands
     `seq + seg_len` back to the caller as the new SND.NXT; the close path then sets SND.MAX to
     it). But that same procedure - the ONE place every segment leaves a connection through -
     carries a second rule: a segment of zero sequence length offered at SND.FIN_SEQ + 1, while
     the FIN is still unacknowledged, has the FIN flag put back on, its sequence number
     DECREMENTED to SND.FIN_SEQ and its length set to one. So the model never emits a bare
     acknowledgement one past its own unacknowledged FIN; it retransmits the FIN with the current
     acknowledgement number instead, and SND.NXT does not move (the rewritten segment hands back
     the same `seq + seg_len`).
   * **What the RFCs say.** RFC 793 section 3.3 and RFC 9293 section 3.4 agree that a FIN
     occupies one sequence number, so SND.NXT after it is SND.FIN_SEQ + 1 - no disagreement
     there. The difference is the segment: RFC 793 section 3.9 and RFC 9293 section 3.10.7.4
     prescribe `<SEQ=SND.NXT><ACK=RCV.NXT><CTL=ACK>` for the acknowledgement a connection sends
     on receiving a peer's FIN, i.e. a pure ACK at SND.FIN_SEQ + 1 with no FIN flag. Nothing in
     the RFCs forbids the reference's segment either - a retransmission of an unacknowledged FIN
     is always allowed, and both segments acknowledge the same RCV.NXT, so the close completes
     identically - but it is not the segment the event-processing rules name, and its sequence
     number is one lower.

   What it cost before it was fixed, measured on the `tcp-transfer` case over all ten seeds:
   our last segment's sequence number was one higher than the reference's on BOTH connections
   (server 840361 vs 840360, client 250514 vs 250513), and so was the sum of each series
   (222082575 -> 222082576; 53107219 -> 53107220). Nothing else moved: the segment counts (405
   and 212), every other sample of both series, the congestion window, the delays and the byte
   counts were already identical.

   **How it hid, which is the part worth keeping.** The case compared that series by `count`
   alone, and `count` is the one reduction of it that cannot see a sequence number at all;
   `max`, `sum` and `last` of the SAME samples all miss by one against the case's declared 0.5
   band and fail on every seed. The case's own notes then asserted the opposite twice - "the same
   405 segments with the same sequence numbers" and a spot check of "the first two data segments"
   out of 405. The case now compares `max` of that series as well, so this quantity cannot hide
   again, and the measured counterfactual is in the commit: with the fix reverted, the case
   reports 7 pass / 1 fail instead of 8 pass / 0 fail.

   Smallest reproducing scenario, and the module's own test for it: a **simultaneous close**.
   Both FINs cross on the wire, so each side acknowledges the peer's FIN while its own is still
   in flight, and the acknowledgement goes out as the FIN again at the FIN's own sequence number
   (`tests/test_handshake.cpp`). The `tcp-transfer` case reaches the same rule the slow way: the
   server's FIN is the last frame of a 4.8 s transmit queue, so the client's FIN arrives before
   the acknowledgement of the server's.

   **One companion rule, and an open reachability question.** The same procedure in the reference
   also puts the FIN on a segment that REACHES the FIN's sequence number - zero length offered at
   SND.FIN_SEQ exactly, or the last data segment when `Send FIN with Data` is enabled. On our
   side that half lives in the callers (`send_data` with `with_fin`, `send_fin_segment`), because
   they own the send sequence variables the piggyback moves, and the two agree for every path we
   can produce: when the close path is ready to send the FIN, it sends it, so no zero-length
   segment is ever offered at SND.FIN_SEQ in between. What is NOT settled is whether some path
   can offer one there - a pure acknowledgement emitted after the application's CLOSE but before
   the FIN leaves - in which case the reference would turn it into the FIN and we would not. It
   is unreachable in every scenario the module's tests and the validation case produce, and it is
   recorded here rather than guessed at: the honest next step is the lossy case, where the close
   overlaps retransmission.

## Determinism

`collect_data` finds the packets a segment carries by binary search over the append-ordered send
store, and the reassembly buffer is a deque that is appended to in order (it is merged, not
re-sorted, and only if an append ever breaks the order), so neither the send nor the receive path
is quadratic in the queue depth. Both were. Measured on a clean non-sanitised Release build,
identical delivered bytes in every row:

| scenario | before | after |
|---|---|---|
| 32000 x 1000-byte packets handed over in 1 batch | 599 ms | 214 ms |
| the same in 256 batches (shallow send store) | 441 ms | 220 ms |
| 16000 x 500-byte segments, receiver never drained | 1767 ms | 88 ms |
| the same with the receiver draining | 344 ms | 107 ms |

The module draws no random numbers. All timers are integer picosecond times: the slow-timer
quantisation and the delayed-ACK grid are computed with integer division on `SimTime`, never with
doubles, and the only doubles are the attribute values and the RTT estimator state (per
connection, so their evaluation order is fixed). Nothing iterates an unordered container, and no
decision depends on a pointer value, on wall-clock time or on the partitioning. `tests/
test_determinism.cpp` runs two connections over four nodes with a deterministic loss pattern for
1/2/4 partitions × 1/2/4/8 threads and compares every statistic sample, application event and
segment byte-for-byte.

## Validated against the reference simulator (2026-12-10)

`tcp-transfer` (`sim/validation/cases/tcp-transfer.md`) is the first comparison of this module
against real OPNET Modeler 14.5: one bulk transfer of 584008 bytes over a 1 Mbit/s serial link
with a 25 ms one-way propagation delay, lossless, ten paired seeds on each side. Eight statistics
are compared and all eight pass; six of them are **bit-identical**, and the two that are not
differ by amounts that are accounted for:

| statistic | reduction | reference | ours | band |
|---|---|---|---|---|
| `TCP.Traffic Received (bytes)` at the client | sum | 584008 | 584008 | 0.5 |
| `TCP.Traffic Received (bytes/sec)` at the client | sum/time | 40276.413793103449 | the same | 1e-6 |
| `TCP.Load (bytes)` at the server | sum | 584008 | 584008 | 0.5 |
| `TCP Connection.Sent Segment Sequence Number` at the server | count | 405 | 405 | 0.5 |
| `TCP Connection.Sent Segment Sequence Number` at the server | max | 840360 | 840360 | 0.5 |
| `TCP Connection.Congestion Window Size (bytes)` at the server | max | 70622 | 70622 | 0.5 |
| `TCP.Delay (sec)` (global) | max | 4.9649520000000376 s | 4.9649520000000003 s | 1e-10 s |
| the transfer's response time | mean | 5.6807449998710746 s | 5.6807439999999998 s | 1e-5 s |

Eight comparisons are not eight independent agreements, and the difference is worth stating
because the headline number is the one people quote. The client's `TCP.Traffic Received
(bytes/sec)` reduced as sum/time is the SAME sample set as its `(bytes)` sum divided by the
window length - both models write the byte count and then a 0.0 into the rate statistic - so it
cannot disagree unless the byte sum already does. Counted as quantities, the eight are six: the
584008-byte stream (at both ends), the 405-segment count, the highest sequence number of that
same series, the peak congestion window, the TCP-level duration and the response time. The row
for `max` of the sequence-number series exists because of issue 16: until 2026-12-10 the series
was compared by `count` alone and that row's quantity was wrong by one on every seed.

And one more agreement worth naming because it is not in the table: the sender's round-trip-time
estimator. `TCP Connection.Segment Round Trip Time (sec)` at the server is **16 samples with a
mean of 0.32819923635911075 s on both sides**, identical to all seventeen printed digits - so the
Jacobson estimator, its sampling policy for data segments and its slow-timer granularity
rounding all agree exactly. It is not a compared statistic only because the harness compares one
number per run and this is the second thing the series says; the first is issue 15 above.

What that pins, beyond the numbers: the server puts out 405 segments carrying the same 405
sequence numbers - which is a statement about the whole series and is true since issue 16 was
fixed, checked sample by sample on seed 1 and through the `count` and `max` reductions on all
ten. (It was NOT true when this section was first written, and it said so anyway: the 405th
sequence number differed by one. The claim was corrected on 2026-12-10, together with the
reduction that lets it be checked at all.) Beyond the series: the SYN-ACK leaves at 1.0254080 s
on both sides; the standalone acknowledgement of the request leaves at 1.2 s exactly on both
sides, on the absolute 200 ms delayed-ACK clock grid; the congestion window runs
2920/4380/5840/... in 1460-byte steps 24.112 ms apart through slow start, crosses
`ssthresh` = 65535 and ends at 70622 on both sides; and the TCP-level duration of the transfer
agrees to 3.7e-14 s, which is the floating-point noise of their double clock.

The residual 1.0e-6 s in the response time is **not** ours: their generic server spends
`1e-6 s per byte of the file` plus a small overhead drawn from their generator before it hands
the data to TCP - MEASURED over the ten runs as their response time minus ours, mean 1.000e-6 s,
range 8.94e-7 .. 1.17e-6 s, sd 8.31e-8 s - and our harness reproduces the 0.584 s but
deliberately not the draw. The TCP-level duration is free of it because that offset sits in both
ends of its subtraction.

What it does NOT exercise: anything a loss triggers. Fast retransmit, fast recovery, the RTO
timer, SACK and the whole duplicate-acknowledgement path are untouched at this operating point -
nothing is lost, so no duplicate acknowledgement is ever generated and neither side writes a
single `TCP.Retransmission Count` sample. A deterministic-loss case (their
`tcp_traffic_analyzer`, which drops by arrival sequence number, against our own drop hook) is the
obvious next one and needs no new tooling.

## Tests

`netlab_tcp_tests` (Catch2), 76 cases:

| file | what it pins |
|---|---|
| `test_params.cpp` | attribute defaults, symbol maps, all presets and their override counts, the flavour derivation, raw values outside a symbol map, unknown symbols (T-32, T-40) |
| `test_segments.cpp` | on-wire sizes with and without options, the `netaddr` header round trip, the delayed-ACK grid, Nagle, both silly-window rules, window advertisement, window scaling, timestamps, MSS auto-assignment and buffer adjustment, PUSH/urgent, segmentation (T-01, T-04..T-08, T-18, T-19, T-31, T-32) |
| `test_handshake.cpp` | handshake and teardown timing in picoseconds, ISS, RST paths, TIME_WAIT restart, passive reset, connection threshold, port allocation, connect/data limits, FIN in SYN_RCVD, the simultaneous close and its FIN rewrite (issue 16) (T-02, T-03, T-22..T-28, T-34, T-39) |
| `test_rtt.cpp` | the estimator against hand-computed values, timer-granularity quantisation, Karn, the RTO back-off sequence (T-11, T-12, T-13) |
| `test_cc.cpp` | slow start, congestion avoidance, timeout recovery, Tahoe/Reno/New Reno trajectories, the idle restart, the persist probe, ECN (T-09, T-10, T-14..T-16, T-20, T-21, T-33) |
| `test_sack.cpp` | option negotiation, block lists, hole-only retransmission, scoreboard clearing (T-17) |
| `test_throughput.cpp` | the bandwidth-delay-product limit, the AIMD square-root law, SACK vs Reno ordering |
| `test_stats.cpp` | every write point of a ten-packet transfer, the per-connection dimension and annotation (T-29, T-30) |
| `test_determinism.cpp` | T-37, including a scenario in which both streams use the same initial sequence number, so the harness's drop filter cannot tell them apart by `(port, sequence)` alone |
| `test_regress.cpp` | the invariants the review pass found broken: a retransmission overlapping RCV.NXT is delivered once, the advertised window stays inside the receive buffer, an initial sequence number above 2^31 behaves like a low one (urgent data, Karn, SACK recovery), a SEND on a listening connection emits nothing, a re-bound listener's statistics use the new connection id, `Active Connection Count` never goes negative, no resend requests ECT, a reordered stale acknowledgement leaves the sender probing, a CWR stops the ECE echo, and SACK recovery retransmits one segment per hole |

Not covered here: T-35/T-36 (TPAL and UDP sessions — other modules) and T-38 (the multi-seed
comparison against a real OPNET run, which needs the validation harness).
