# Case notes: `tcp-transfer`

The case itself is **data in code** (`sim/modules/validate/src/case_tcp_transfer.cpp`, its own
translation unit; `cases.cpp` carries one line for it and `runner.cpp` one line for its runner).
This file is the long form of its justification - every parameter of the two scenarios set against
the other one - plus the recipe for the reference side.

## What the case is

One TCP connection carries a bulk transfer over a bandwidth-limited serial link with a real
propagation delay, on a **lossless** path:

```
client ------------- 1 Mbit/s, 25 ms one way ------------- server
  app                                                        app
  tcp   (tcp_manager_v3 / tcp_conn_v3, the real model)       tcp
  ip    (the harness's relay and link transmitter)           ip
```

The client opens the connection at t = 1 s and sends a 512-byte request; the server spends its
service time (0.584 s - a measured parameter of the reference scenario, see below) and then answers
with 584 000 bytes in 73 application packets of 8 000 bytes followed by an 8-byte end marker; both
sides close. Runner: `tcp-transfer` in `case_tcp_transfer.cpp`.

What it exercises, in one run: the three-way handshake, segmentation of a byte stream into
1460-byte segments, the receiver's delayed-ACK clock (including the standalone acknowledgement it
forces out when the server has no data to carry it), **slow start from an initial window of
2 × MSS up to `ssthresh` = 65535 and congestion avoidance beyond it**, the receive-window limit,
the send-delay accounting (CWND- then RCV-WND-limited), the Jacobson RTT estimator (measured but
never acted on, because nothing is lost), and the graceful close.

What it does **not** exercise, and the case is only as good as this sentence is honest: anything a
loss triggers. Fast retransmit, fast recovery, the RTO timer, SACK and the whole
duplicate-acknowledgement path are untouched - measured on both sides, neither writes a single
`TCP.Retransmission Count` sample.

## Why this operating point and not a lossy one

The case's whole value rests on the behaviour being **deterministic**: constant sizes, a fixed
start time, no random loss, no random destination. Ten seeds on each side then exist to *prove*
that rather than to average anything, and where it holds the verdict takes the exact branch
`|d| <= Δ` of `sim/docs/validation.md` section 2 - the strongest statement the harness can make.
A disagreement at this operating point is therefore a modelling difference and nothing else.

MEASURED, 2026-12-10, and it is *almost* what that paragraph claimed: our side is bit-identical
over its ten seeds for all eight statistics, and the reference side is bit-identical for its six
counts and sums - 584008 bytes twice, 405 segments, a highest sequence number of 840360, 208
congestion-window samples, a peak of 70622 - but **not** for the two times. Its response time
spans 5.6807448935144187 s to 5.6807451745022357 s over the ten, a range of 2.81e-7 s (its
standard deviation is 8.31e-8 s, and the HALF-range, 1.4e-7 s, is the number two other files
used to quote as the range). That spread has one cause and it is named
below: the overhead term of their generic server's service time, which is drawn from their
generator. So six of the eight verdicts take the exact branch and two take TOST. The case is not
weaker for it - a 2.81e-7 s spread on a 5.68 s quantity is a 5e-8 relative spread, and the band is
1e-5 s - but "both sides deterministic" was an assumption and is now a measurement with an
exception in it, which is worth more than the tidier sentence.

A lossy point is the obvious next case and it is **not** done here. If it is added, the loss
pattern must be deterministic - a fixed drop at a fixed segment, or a fixed-interval dropper -
never a random one, or the comparison measures the two random-number generators instead of the two
models. The reference side already has the machinery: the installation ships a `tcp_traffic_analyzer`
node that discards segments **by arrival sequence** ("drop the 5th and the 10th segment"), and four
scenarios built on it (`TCP-Default_with_one_drop`, `-Tahoe-`, `-Reno-`, `-SACK-`); our side has a
deterministic drop hook in the `tcp` module's own test harness. That is a second case, not a change
to this one, because this one's exactness is what makes it a regression gate.

## The correspondence problem, stated before the parameters

The reference side drives TCP through its application framework: an **FTP get** defined in an
`Application Config` node, scheduled by a `Profile Config` node, carried by the
`gna_ftp_cli`/`gna_clsvr_mgr` pair over TPAL (`tpal_intf_tcp_v3`) to `tcp_manager_v3`.

Our `apps` module implements that framework - the configuration objects, the profile manager, the
FTP manager and client, TPAL and its session statistics - but **not its TCP transport interface**:
`tpal_intf_tcp_v3` is an open item (`sim/docs/apps.md`, "Transport"), and every test of that module
runs over Direct Delivery. So our side cannot run FTP over TCP today.

What the harness does instead is reproduce, exactly, **what the framework puts on the connection**,
and compare at the TCP layer. From `sim/docs/spec-udp-apps.md` §6.2, §9.1 and `sim/docs/spec-tcp.md`
§12.2, an FTP get over TPAL/TCP is:

| what the framework does | our harness application |
|---|---|
| one TCP connection per file, to port 20 | the same |
| client sends a request of `FTP_GET_REQUEST_SIZE` = 512 bytes with `command` = CLOSE | one 512-byte application packet |
| TPAL wraps each application packet in a **zero-size** wrapper, so nothing is added to the byte stream | nothing is added |
| server segments the response by `Application: Segment Size` (64 000 bits = 8 000 bytes) into whole application packets | 73 packets of 8 000 bytes, in one event |
| server then sends a 64-bit (8-byte) CLOSE_CONFIRM packet, then issues CLOSE to TCP | an 8-byte packet, then CLOSE |
| client issues CLOSE when the marker arrives | the same |
| the generic server spends a **service time** before it answers: MEASURED at `1e-6 s per byte of the file` = 0.584 s, plus an overhead of 1.0887e-6 s drawn from its generator | the same 0.584 s (`server_service_s_per_byte`); the overhead is deliberately NOT reproduced |

Three things that correspondence does **not** carry, and what each costs:

1. **The application-layer statistics are not comparable.** `Client Ftp.Traffic Received
   (bytes/sec)`, `Download File Size (bytes)` and the `Ftp.*` globals are written by a model we do
   not have. Only the transfer time is compared across the application boundary, and it is
   compared as a *quantity* under two different names (below).
2. ~~**The server's service time is assumed to be zero.**~~ **MEASURED, and it is not** (2026-12-10).
   Their generic server computes `O + size/(8·P)` from the `Server: Advanced Server
   Configuration` of the node, and the shipped scenario leaves that attribute at its default. The
   default is not "no delay": the 512-byte request reaches the server's application at
   t = 1.080664 s and the server hands all 584008 bytes to TCP in one instant at
   t = 1.6646650886677068 s, so the service time is **1e-6 s per byte of the file = 0.584 s**,
   plus a small overhead whose value moves with the seed - MEASURED over the ten captured runs as
   their response time minus ours: **mean 1.000e-6 s, range 8.94e-7 .. 1.17e-6 s (2.81e-7 s
   wide), sd 8.31e-8 s**. (Seed 1's own draw is 1.0887e-6 s, and the trajectory table below is
   seed 1, which is why that number appears there; quoting it as "the" overhead, or the half-range
   1.4e-7 s as "the range", is what this paragraph used to do.) Our side reproduces the 0.584 s as the parameter `server_service_s_per_byte` and
   deliberately not the overhead: inventing a distribution for it would be modelling their random
   number stream rather than their protocol.

   It was not "the transfer time and nowhere else", either, which is why this entry is worth its
   length. 0.584 s outlasts the **200 ms delayed-ACK clock tick**, so the server has no data to
   send when the request's acknowledgement comes due and emits it as a **segment of its own**, at
   t = 1.2 s exactly on the absolute 0.2 s grid. That is one whole segment in the segment count -
   405, not the 404 this file predicted before the measurement.
3. **`TCP.Load (packets)` and the per-connection packet counts differ in meaning if the
   application packet sizes ever differ.** They do not here (73 × 8 000 + 8), which is why
   `file_bytes` is required to be a whole number of `app_segment_bytes` as well as of `mss_bytes`;
   the runner and the reference-side builder both refuse anything else. The packet counts are
   nevertheless not compared, because they are a property of the application layer and not of TCP.

## Every parameter, and why it has that value

| parameter | value | why, and how it corresponds |
|---|---|---|
| `link_rate_bps` | 1e6 | A round 1 Mbit/s instead of the shipped scenario's DS1 (1 544 000 bit/s) for one measured reason: our time grid is integer picoseconds, so a transmission time is `llround(bits/rate)` and at 1 Mbit/s **every** frame of this case is a whole number of picoseconds (1 bit = 1 000 000 ps, a 1500-byte datagram = 12 ms exactly). At 1 544 000 bit/s one bit is 647 668.39 ps and every frame carries up to half a picosecond of rounding, which accumulates over ~1200 frames. The rate is low enough that the link is the bottleneck by a wide margin and high enough that the run is 15 s of simulated time. |
| `prop_delay_s` | 0.025 | A **real** round-trip time: 50 ms of propagation, which is what makes slow start visible as a staircase instead of a step. The shipped scenario leaves the link's `delay` attribute at the symbol "Distance Based", which in it is about 100 m of distance, i.e. a third of a microsecond - the round trip there is pure serialisation. The reference-side builder sets the attribute to this number. |
| `mss_bytes` | 1460 | Pinned explicitly on **both** sides rather than left at "Auto-Assigned". Auto-assignment reads an interface MTU on each side (ours: the node attribute `first interface mtu`, 1500 if absent, minus 40; theirs: the IP interface of a PPP node), and two MTU defaults that happen to agree are not a parameter of the case. 1460 = 1500 - 20 (IP) - 20 (TCP), the Ethernet-sized value their own symbol map calls "Ethernet". |
| `ip_header_bytes` | 20 | The IP header the link carries per segment. Their link's `packet formats` attribute is `ip_dgram_v4`, and `IPC_DGRAM_HEADER_LEN_BITS` is 160 in the installed headers. |
| `link_header_bytes` | 7 | **MEASURED, and the sentence this row replaces was wrong.** It used to read "nothing else is added below IP on a PPP interface, so the frame on the wire is exactly 20 + 20 + payload bytes". The frame is 20 + 20 + 7 + payload. Three independent measurements of the same number, all from the reference's own `TCP.Segment Delay (sec)` series on a 1 Mbit/s link with 25 ms of propagation: an unqueued SYN's delay is 25.408 ms, so 51 bytes = 24 (TCP with the MSS option) + 20 + 7; an unqueued full data segment's is 37.056 ms, so 1507 = 1460 + 20 + 20 + 7; and two segments back to back give 49.112 ms, so 3014 = 2 x 1507. Then confirmed independently in the installed library: `IPC_PPP_HEADER_SIZE_BITS` is **56**. Over the 401 data segments the 7 bytes are 2807 bytes = **22.456 ms** of serialisation the reference pays, so leaving them out is a difference in the scenario that lands in every compared time. |
| `recv_buffer_bytes` | 65535 | The shipped scenario's own choice, kept. It is also the largest window reachable without window scaling (disabled on both sides), and it equals the initial `ssthresh` the model sets when the first SYN goes out - so slow start runs all the way to the window limit and congestion avoidance takes over there, which is the trajectory this case is about. The bandwidth-delay product is 1e6 × (0.05 + 0.012) / 8 ≈ 7 750 bytes, so the window is about 8.5 times the pipe and a standing queue forms at the bottleneck. That queue is deterministic and is part of what is compared. |
| `file_bytes` | 584 000 | `lcm(1460, 8000) × 50 = 584 000`: a whole number of maximum-sized segments (400) **and** a whole number of 8 000-byte application packets (73), so the segment count and the application-packet count are both exact and neither side has a short last segment to argue about. Both the runner and the reference-side builder refuse a `file_bytes` that breaks either divisibility. The size costs 4.80 s of serialisation, which leaves the whole connection inside a 15 s run. |
| `request_bytes` | 512 | `FTP_GET_REQUEST_SIZE` of their FTP client, measured from the model and recorded in `spec-udp-apps.md` §9.1. Not a free parameter: it is what their scenario sends. |
| `close_confirm_bytes` | 8 | The 64-bit CLOSE_CONFIRM packet their server sends after the response (`spec-udp-apps.md` §7, "A 1-byte packet with `command` = CLOSE ... a CLOSE_CONFIRM packet is sent (format `gna`, size 64 bits)"). It is 8 bytes of the byte stream and it is why the compared total is 584 **008** and not 584 000, and why the server sends 401 data segments and not 400. Also not a free parameter. |
| `app_segment_bytes` | 8000 | Their `Application: Segment Size` default, 64 000 **bits**. The attribute is in bits and the model reads it unconverted, which is recorded in `spec-udp-apps.md` §6.2; 8 000 bytes is the same number in the unit the harness works in. |
| `server_port` | 20 | The FTP well-known port of their service table (`spec-udp-apps.md` §6.3). RFC 959 assigns 20 to the FTP *data* connection, which is the one their model opens. |
| `start_s` | 1.0 | The transfer starts one second into the run: late enough that the window's warm-up edge sits in silence, early enough that a 15 s run holds the whole connection with room to spare. On the reference side this is the profile's `Start Time` = `constant (1)` with the application's `Start Time Offset` = `constant (0)`; the shipped scenario used 100 and 1, which would have cost 100 s of simulated time per seed for nothing. |
| `server_service_s_per_byte` | 1e-6 | Their generic server's service time per byte of the file, measured above. Not a free parameter: it is what their scenario does, and it decides the segment count. |
| `duration_s` / `warmup_s` | 15 / 0.5 | The window `[0.5, 15)` s must contain the **whole** connection, because the transfer time is written when it closes. Nothing is written before t = 1 s or after about 6.7 s, so both edges sit in silence - which is what step 4 of "adding a case" in `sim/docs/validation.md` asks for: a window edge must never fall on a write instant, where a few picoseconds of the reference simulator's own clock drift decide a whole sample. (The coax case had an edge exactly on one and documents its own violation; this case has none, and the measured drift envelope there was ±14 ps against 500 ms of margin here.) |
| `seeds` | 1, 9001, ..., 73001 | Ten widely separated seeds, the same list on both sides so the replications are paired. Our side draws no random numbers at all at this operating point, so all ten of ours are bit-identical. MEASURED on the reference side: every count and every sum is bit-identical over its ten too, and only the two TIMES carry a spread - 8.3e-8 s of standard deviation on the response time, which is their server's service overhead and nothing else. So five of the seven verdicts take the exact `\|d\| <= Delta` branch and two take TOST. Separated rather than consecutive because that is the form the reference simulator's seed stream was checked in (`sim/docs/validation.md` section 12). |
| `partitions` / `threads` | 2 / 2 | Two nodes, one link, nothing shared, so the model really occupies two partitions and the gate exercises the parallel engine. The cross-partition stream delay is the 25 ms propagation, a comfortable lookahead. `RunOutcome::partitions` reports 2, so the determinism gate's coverage claim is the coverage it ran. Since 2026-12-10 a ctest section runs this case over 1p/1t, 2p/2t and 2p/8t and checks that report (`modules/validate/tests/test_endtoend.cpp`); before that the only determinism check on it was a human running `netlab-validate determinism tcp-transfer`, which is not a gate. |

### The TCP parameters, row by row

The reference scenario's two hosts both carry the `TCP Parameters` compound. The whole 32-row
value was read out of the shipped scenario by generating scenario code for it
(the generator's read-back, 2026-12-10) and is reproduced on our side by the runner. Measured, it is
the compound's own `Default` symbol with six rows overridden:

| row | reference value | ours |
|---|---|---|
| Maximum Segment Size | Auto-Assigned → **1460** (set by this case) | `TCP Parameters.Maximum Segment Size` = 1460 |
| Receive Buffer | **65535** | `TCP Parameters.Receive Buffer` = 65535 |
| Fast Retransmit | **Disabled** | `TCP Parameters.Fast Retransmit` = Disabled |
| Fast Recovery | **Disabled** | `TCP Parameters.Fast Recovery` = Disabled |
| Initial RTO | **1.0** | `TCP Parameters.Initial RTO` = 1.0 |
| Minimum RTO | **0.5** | `TCP Parameters.Minimum RTO` = 0.5 |
| everything else | the `Default` symbol | preset `"Default"` |

And the `Default` symbol itself, measured from the installation and compared row by row with
`tcp_preset("Default")` plus the base defaults of `TcpParams`: Version/Flavor Unspecified,
Receive Buffer 8760, Receive Buffer Adjustment None, Receive Buffer Usage Threshold 0.0, Delayed
ACK Mechanism Segment/Clock Based, Maximum ACK Delay 0.200, Maximum ACK Segments 2, Slow-Start
Initial Count 2, Fast Retransmit Enabled, Duplicate ACK Threshold 3, Fast Recovery Reno, Window
Scaling Disabled, Selective ACK Disabled, ECN Disabled, Segment Send Threshold MSS Boundary,
Active Connection Threshold Unlimited, Nagle Algorithm Disabled, Karn's Algorithm Enabled,
Timestamp Disabled, Initial Sequence Number Auto Compute, Retransmission Thresholds Attempts
Based, Initial RTO 3.0, Minimum RTO 1.0, Maximum RTO 64, RTT Gain 0.125, Deviation Gain 0.25, RTT
Deviation Coefficient 4, Timer Granularity 0.5, Persistence Timeout 1, Connection Information Do
Not Print, Acceleration Disabled. **Every row agrees with ours.** That is a fidelity check of
`sim/modules/tcp/src/params.cpp` that passed before a single number was compared, and it is worth
recording as such: the preset table was written from the model's own files, and the shipped
scenario is an independent copy of the same table.

Fast Retransmit and Fast Recovery being Disabled is the shipped scenario's choice and it is kept.
It cannot matter at this operating point - nothing is lost, so no duplicate acknowledgement is ever
generated - and keeping it means one fewer difference from the scenario the reference numbers come
from.

## What cannot be made to correspond, and what it costs

* **The transfer time is published under two different names.** Theirs is `Client Ftp.Download
  Response Time (sec)`, written by their FTP client and defined as *now minus the instant the
  session open was requested*, connection set-up and tear-down included (`spec-udp-apps.md` §9.1,
  "Common client behaviour" and §9.1 FTP). Ours is `Harness.Transfer Response Time (sec)`, written
  by the harness's own application between exactly those two instants: the OPEN command it issues
  at `start_s`, and the CLOSED status indication TCP hands it. The case maps the one pattern onto
  the other, which the case API supports (the statistic key is ours, `opnet_pattern` is theirs).
  The cost is that the two names cannot be checked against each other by a reader of the run
  directory - only this paragraph ties them together - and that the quantity includes everything
  their application framework does between those two instants and ours does not. MEASURED, that is
  exactly one thing and it is 1.0887e-6 s: the overhead term of their generic server's service
  time. The 0.584 s bulk of that service time our side reproduces; the two TPAL hops (their session
  open → TCP OPEN, and TCP CLOSED → TPAL → FTP client) really are zero simulation time, which the
  decomposition in `analytic.ref` confirms to 5e-16 s. That 1.0887e-6 s is what the 1e-5 s band
  covers and the whole reason this statistic has a band five orders looser than the TCP-level
  duration's. Publishing their statistic name for a number a different process computed would have
  been worse: the run directory would then claim an FTP model we do not have.
* **Retransmission counts are not compared, because neither side writes one - now measured on
  both.** `TCP.Retransmission Count` is written only when a retransmission happens, and at this
  operating point none does. A statistic that was never written still gets a summary row in their
  export and the harness **refuses** to read that as a zero (`sim/docs/validation.md` section 12),
  which is the right behaviour and makes "0 retransmissions" uncomparable through the reference
  file. Both halves of the claim are now checked rather than argued: the runner refuses the run
  unless both of our TCPs wrote zero retransmission samples, and the reference's own summary
  export of the captured run shows `Logical Network.client.TCP.Retransmission Count` and the
  server's with **every column empty, the element count included** - the third of the three
  never-written shapes section 12 tabulates. So the two sides agree that nothing was
  retransmitted, and the agreement is a measurement; what cannot be done is to put "0" in
  `opnet.ref`, because a reference number has to come from a sample and there is none. The honest
  comparison of retransmission counts needs the lossy case.
* **The congestion window is compared through ONE reduction of its series, `max`, and by hand
  on the series itself.** The harness reduces a series to one number per run; a trajectory is a
  sequence. `max` is compared and passes exactly (70622 on both sides). `count` and `mean` are
  **not** compared, and the reason is a real difference rather than a limitation of the harness:
  our model writes the statistic once more than theirs, at connection establishment, with the
  initial window. Their series starts at the first acknowledgement with 4380; ours starts at
  2920. The 208 values after that are identical. So a `count` of our series is high by exactly 1
  and a `mean` is pulled towards the initial window by `(cwnd_0 - mean)/n`
  = `(2920 - 61285.918269230766)/209` = -279.26 bytes = **-0.456 %** here (their mean is
  61285.918269230766 over 208 samples and ours is 61006.65550239234 over 209; an earlier version
  of this bullet and of issue 14 divided their sample sum by 210 and published 60702.24, which is
  no reduction this project computes), while
  `max`, `min` and `last` are untouched. It is written up as issue **14** in `sim/docs/tcp.md`
  with its smallest reproducing scenario, and the sample-by-sample comparison is in "The capture"
  below. That is the lesson the coax case left behind - "a statistic's *shape* has to be compared
  on the series, not on a reduction" - and it is the second time it has paid.
* **The round-trip-time series are not compared, and one of them disagrees.** The sender's
  agrees exactly - `TCP Connection.Segment Round Trip Time (sec)` at the server is 16 samples with
  a mean of 0.32819923635911075 s on both sides, to all seventeen printed digits, which pins the
  Jacobson estimator, its sampling policy for data segments and its slow-timer rounding together.
  The client's does not: theirs has 1 sample, ours has 2, and the extra one is written when the
  server acknowledges the client's FIN with a value of exactly `(1 - rtt_gain)` times the previous
  estimate - what a sample of ZERO produces, because a FIN acknowledged 50.752 ms later is 0 whole
  slow-timer ticks at a granularity of 0.5 s. It is issue **15** of `sim/docs/tcp.md`, with its
  reproducer. It is not added to the comparison because the honest reduction of it would be a
  `count`, and a `count` that differs by one is the disagreement itself rather than a test of
  anything else; it belongs in the module's doc and in the lossy case, where the estimator does
  work that matters.

* **`TCP Connection.Flight Size (bytes)` and the global `TCP.Segment Delay (sec)` are not
  compared, and both are written a different number of times - NOT in the same shape as the
  congestion window.** MEASURED over all ten seeds of both sides (theirs from the per-seed
  summary exports, ours from the ten run directories; every seed gives the same numbers):

  | statistic | reference writes | our writes | difference | peak |
  |---|---|---|---|---|
  | `Flight Size (bytes)`, server | 871 | 609 | -262 | 64240 on both, exactly |
  | `Flight Size (bytes)`, client | 482 | 3 | -479 | 512 on both, exactly |
  | `TCP.Segment Delay (sec)`, global | 616 | 617 | +1 | 0.50508800000001219 s on both |

  So the peak amount of unacknowledged data - what says whether the send window behaves the same
  - agrees exactly on both connections, and the difference is in the write POINTS: the reference
  writes the flight size at the end of its send-buffer processing and in its send-delay recorder
  as well, so it writes even when no segment was produced, and the client - which receives 401
  segments and sends only one with data - is where that diverges most. The earlier version of
  this bullet called it "the same picture as the congestion window" (which is +1 write) and rested
  on one seed; -262 and -479 are neither. None of the three is a compared statistic because a
  captured reference entry needs a sample series and these were exported only as summaries: one
  more conversion per seed, and the cheapest thing the next capture of this case could do.
  Recorded as part of issue **14** of `sim/docs/tcp.md`.

* **The bottleneck queue is ours, not theirs.** Their IP output interface has a real subqueue with
  its own statistics and a configurable size; our relay's wire has an unbounded FIFO. At this
  operating point the standing queue is about 57 kB and their default output queue does not
  overflow (checked: their run writes no retransmission and the delivered byte count is exact), so
  the two agree - but a case that pushed the queue to its limit could not be compared this way.

## The reference side

Built **by program**, never in the GUI: `nltcp.em.c` in `~/netlab-oracles/opnet/ema/` (outside this
repository, with the reference tooling). The program reads the installation's own shipped TCP
example scenario `slow_start_and_congestion_avoidance` - which is already exactly this topology, a
ppp workstation and a ppp server on one serial link driven by an FTP get - locates the five objects
it has to touch **by name**, sets this case's seven parameters on them, and writes the result under
a new base name. The installation is never written to, and the diff against the shipped scenario is
exactly the program's argument list:

```
nltcp.em.x NLTCP-ssref NLTCP-xfer 1e6 0.025 584000 1460 65535 1.0 0.0
```

(`NLTCP-ssref` is a copy of the shipped scenario under this case's VM name prefix.) What it sets:
the link's `data rate` and `delay`, the two hosts' `Maximum Segment Size` and `Receive Buffer`, the
FTP `File Size`, the profile `Start Time` and the application `Start Time Offset`. Everything else
is the
shipped scenario's own value - including the TCP rows tabulated above, the `Command Mix` of 100 %
(every FTP command is a get, so the bulk flow is server → client), the `Inter-Request Time` of
`constant (3600)` (so exactly one transfer happens in a 15 s run), the `Repeatability` of "Once at
Start Time", and the `PPP_DS1_int` link model with its `packet formats` of `ip_dgram_v4`.

The probe list is written under the same base name, with one probe per compared statistic and
`capture mode "normal"` on every one of them, so a probe-collected series is the raw sample series
and reduces with exactly our own arithmetic.

### Two measured traps of the scenario builder, one of which was not one

1. **The `mod_dirs` report is a WARNING, and the earlier version of this paragraph was wrong.**
   The installation's `mod_dirs` preference names the user model directory only, so the generator's model write step
   cannot resolve the shipped node and link models and reports *"There are missing model files. Be
   advised that the current network model will be missing attribute data"*, naming all six. Read
   back through the generator, the written model then appears to have lost the **deepest
   leaves** of every promoted compound attribute - the FTP file size, the profile start time, the
   subnet's grid unit - which is what this file used to say had happened.

   It had not. The decisive test is the one this file already prescribed - run the scenario and
   check the configured quantities in its own statistics - and it says the leaves are all there:
   the FTP `File Size` of `constant (584000)` shows up as 584008 bytes delivered end to end, and
   the profile `Start Time` of `constant (1)` shows up as a first segment at t = 1.0253 s rather
   than the shipped scenario's t = 100. So the loss is in the **read-back**, which suffers the same
   model shortage as the write, and the report is to be treated exactly as `NLSWgen.em.c`'s README
   already treated the identical report on the switched-LAN scenario. (Passing `mod_dirs` to
   the generator's initialisation call is not a workaround and is not needed: a comma-separated list is taken as one
   directory name and the program aborts, and element 0 of the preference array is skipped as a
   program name.) The lesson is about method rather than about this attribute: a read-back through
   the same API that wrote the file is not an independent check, and the only independent check of
   a scenario is to run it and read its statistics.

   What this trap *did* cost, before it was understood, was two hours of not trusting a model file
   that was correct.

1b. **The link's `data rate` was not a parameter and had to be.** The builder set only `delay`, so
   the scenario kept `PPP_DS1_int`'s own 1 544 000 bit/s while this case runs at 1 000 000. The
   first capture therefore compared a 1.544 Mbit/s reference against a 1 Mbit/s netlab run - the
   transfer time came back as 3.9927005705330298 s against our 5.4043840 s - and the 26 % gap was
   entirely the data rate. It is now set numerically on the link object, like `delay`, and the test
   that caught it is the cheapest one available: change one parameter on the reference side and
   check that the number moves by the amount the arithmetic says (3.9927 s to 5.6807 s, and
   4822840 bits / 1e6 = 4.82284 s of serialisation either way).
2. **The old model names.** The shipped scenario's nodes name `ppp_wkstn`, `ppp_server`,
   `Application Config`, `Profile Config` and `Reachability_Info_Config`, and its link
   `PPP_DS1_int`. Those models exist in the installation as `.nd.d` / `.lk.d` files, not as the
   `.nd.m` / `.lk.m` files the extracted read-only copy of the standard library holds, which is why
   a search of that copy finds only the `_adv` variants and suggests, wrongly, that the scenario
   names models that no longer exist.

### Two more measured traps, these of the capture itself

3. **A `-vector_patterns` value must be the EXACT hierarchical name with a leading `...`.** A
   trailing `*` exports nothing at all and says nothing about it, exactly like the comma-separated
   and doubly-elided forms already recorded in `sim/docs/validation.md` section 13. So the three
   per-connection statistics carry their whole annotation suffix in the pattern, brackets and all
   (`<Conn 1 [Ftp]: (Port 20) <-> Logical_Network_client (Port 1024)>`), and so does the FTP
   response time (`<FTP traffic / File Transfer (custom)>`). `cmd.exe` does not treat `<` and `>`
   inside double quotes as redirection, so the pattern survives the batch file unharmed.
4. **These TCP statistics' hierarchical names have no module component**, which is the opposite of
   what the coax capture measured. The name is `<subnet>.<node>.<group>.<statistic>` -
   `Logical Network.client.TCP.Traffic Received (bytes)` - with the annotation column reading
   `client of Logical Network`, even though every probe in the list names a module (`tcp`,
   `application`). A pattern that names it (`...client.tcp.TCP.Traffic Received (bytes)`) matches
   nothing; measured side by side with one that does not, in the same batch. So "does a
   probe-collected local statistic carry its module?" is a property of the **statistic**, not of
   the probe - the ethernet MAC's do, these do not - and it is worth one conversion to settle
   rather than an argument. `tests/test_cases.cpp` pins the rule for this case's patterns.

### One clean-room judgement, recorded rather than left implicit

`sim/CONTRACT.md` keeps every file of the reference simulator out of this repository, and
`sim/docs/validation.md` section 12 goes further for the one capture it kept as an oracle: "the
example project's object names are its model content and are not reproduced". This case's
reference scenario is derived from a SHIPPED scenario, so three of its names are its content and
not ours - the node names `client` and `server`, the subnet `Logical Network`, and the FTP
application's `FTP traffic / File Transfer (custom)`. They appear in this repository in exactly
one role: inside the `opnet_pattern` of a statistic, which is the selector that says *which
statistic a number came from*.

That is deliberate and it is the minimum. A pattern cannot be paraphrased - the converter matches
it literally, a wrong one exports nothing, and `build_reference` refuses a mapping that matched
nothing - so without the names the capture is neither reproducible nor auditable, which is worse
for every purpose the contract exists for. What is NOT reproduced is anything else about that
scenario: no model file, no project file, no probe file, no attribute dump, no EMA source, no
documentation text. The EMA program that derives the scenario, and the generated code it was
written from, live in `~/netlab-oracles/opnet/ema/`, outside this repository.

### The capture

CAPTURED 2026-12-10: ten runs of `NLTCP-xfer`, seeds 1, 9001, ..., 73001, 15 s each,
`-probe NLTCP-xfer -kernel_type optimized`, one `op_cvov -vector_data` conversion per pattern per
seed (70 conversions), staged outside the repository in
`~/netlab-oracles/opnet/ema/refroot/tcp-transfer/staging/` and turned into
`sim/validation/reference/tcp-transfer/opnet.ref` by `netlab-validate parse-export --case
tcp-transfer`. The result containers were deleted from the model directory afterwards.

**Is the reference deterministic here?** Almost, and the almost is measured rather than assumed.
Over the ten seeds every count and every sum is bit-identical - 584008 bytes twice, 405 segments,
a highest sequence number of 840360, 208 congestion-window samples, a peak of 70622 - and only
the two TIMES move: the response time spans 5.6807448935144187 s to 5.6807451745022357 s, a range
of 2.81e-7 s with a standard deviation of 8.31e-8 s, and the global `TCP.Delay` sum moves in its
last two digits. That spread is their server's service overhead and nothing else. So six of the
eight verdicts take the exact `|d| <= Delta` branch of `sim/docs/validation.md` section 2 and two
take TOST.

**The two trajectories, side by side (seed 1).** Reduced by hand from the staged series and from
our own run directory, because this is the comparison a reduction cannot make:

| event | reference | ours | difference |
|---|---|---|---|
| server's SYN-ACK leaves | 1.0254079999999999 s | 1.0254080000000001 s | 2e-16 s |
| server's standalone ACK of the request leaves | 1.2000000000000002 s | 1.2 s | 2e-16 s |
| server hands the file to TCP | 1.6646650886677068 s | 1.664664 s | 1.0887e-6 s (the service overhead) |
| the sequence numbers of **all 405 segments** | 256351 .. 840360 | the same 405 values | **0 mismatches, value for value**; every instant within the 1.0887e-6 s service overhead. Sums 222082575 on both sides |
| the last segment of the close | 840360 (the server's FIN again, acknowledging the client's) | 840360 | 0 - but **840361 before issue 16 was fixed**, which is what the old two-sample spot check could not see |
| cwnd reaches 4380 | 1.7391530886677067 s | 1.739152 s | 1.0887e-6 s |
| cwnd 5840 / 7300 / 8760 | 1.81364 / 1.87607 / 1.90018 s | the same, less 1.0887e-6 s | the same offset |
| cwnd step in the saturated phase | 24.112 ms = 2 x 1507 bytes | 24.112 ms | identical |
| cwnd peak, and when | 70622 at 6.6557450886677447 s | 70622 at 6.655744 s | 1.0887e-6 s |
| cwnd samples | 208, first value 4380 | 209, first value 2920 | **+1, issue 14 of `sim/docs/tcp.md`** |
| segments the server sent | 405 | 405 | 0 |
| last byte delivered | 6.6296170886677439 s | 6.629616 s | 1.0887e-6 s |

Every row but the cwnd sample count is the same number offset by the one microsecond we do not
model - and that is only true since 2026-12-10. What used to stand in the sequence-number row was
"first two data segments, sequence numbers | 256352, 257812 | identical": two samples out of 405,
which is not a comparison of a series and which said nothing about the 405th, where the two sides
really did differ (issue 16 of `sim/docs/tcp.md`). The row above is now the whole series, and it
is also compared by the harness through `max` so that it cannot go stale again. The lesson is
exactly the coax case's, for the third time: a *spot check* of a series is a check of the samples
you chose, and a difference lives in the ones you did not. The
trajectory is `2920, 4380, 5840, ...` in 1460-byte steps on both sides: the window gains one MSS
per acknowledgement, the receiver acknowledges every second segment, so in the saturated phase
the window grows by one MSS per two segment times - and it keeps growing past the receive buffer
of 65535 to 70622, because the congestion window and the send window are separate quantities in
both models.

**The 276 ms the first attempt reported was ours, not theirs.** Before the capture this case's
transfer time was 5.4043840 s against the reference's 5.6807450886677451 s. None of that gap was
congestion control. It was two defects in our own instrument plus one parameter we had assumed:
the propagation delay was added twice (once in the IP relay and again as the stream delay, so the
scenario ran a 100.7 ms round trip while declaring 50.4 ms), the PPP framing was 7 bytes short
(22.456 ms), and the server's service time was assumed to be zero (0.584 s, and one segment).
Each was found by comparing a single measured quantity against the reference's - a SYN's one-way
delay, a full data segment's, and the instant the server's `TCP.Load` sample is written - rather
than by reading our own code. That is the argument for this whole sweep in one paragraph: our
side had been self-consistent and wrong about all three, and no test of ours could have said so.

## When each band was declared, and on what argument

This is the one part of a validation case that cannot be checked by a test, so it is written down
in full and a reviewer can hold the git history against it. No band here was ever widened, and
none was chosen *so that* it would pass. One of them - the last one added, on the highest
sequence number - was declared after its verdict was known, and the verdict it gave was FAIL;
what changed afterwards was the model, towards the reference's behaviour, with the band left
where it was and the failing state recorded in the commit. That is the only direction this file
allows that to go.

| band | declared | the argument, and whether it mentions the observed difference |
|---|---|---|
| 0.5 on each of the two byte sums | commit `87d0d78`, **before any reference run existed** | half a byte on a whole-byte count; no observation involved |
| 1e-6 absolute + 1e-9 relative on the window throughput | the same commit, the same state | the formatting noise of a quotient of two exact binary numbers |
| 1e-5 s on the response time | the same commit, the same state | then: our picosecond grid against their double clock. **Re-justified, not changed**, once the server's service overhead was measured: the band covers the MEAN overhead of 1.000e-6 s with 10.0x and the largest of the ten draws (1.17e-6 s) with 8.5x, which is a weaker argument for the same number and the notes say so. (It used to read "covers that 1.0887e-6 s with 9.2x", using seed 1's draw as if it were the measurement.) |
| 0.5 on the segment count | after seed 1 was known | half a segment on a whole-number count. There is no other defensible value for a count, whatever the observation is |
| 0.5 on the peak congestion window | after seed 1 was known | half a byte on a whole-byte window; likewise |
| 0.5 on the highest sequence number | 2026-12-10, **after the disagreement it exposes was known** | half a unit on a whole-number sequence number, the same unique value as the two above. It is the one band in this table declared in full knowledge of what it would say, and what it said when it was declared was FAIL: our 840361 against their 840360, on every seed. The model was then changed to the reference's behaviour (issue 16) and the band was not touched; the commit holds the measured counterfactual |
| 1e-10 s on the TCP-level duration | after seed 1 was known | `events * ulp(duration)` = 8546 * ulp(15 s) = 1.5e-11 s of drift on their double clock, rounded up once. It does NOT mention the observed 3.7e-14 s, and it is *tighter* than the looser arithmetic arguments available - a band chosen to pass would have been wider, not 2700x the observed difference |

The four bands declared after a reference number was known are the ones to be suspicious of, and
the suspicion is answered the only way it can be: three of them are the unique defensible value
for a whole-number quantity, and the fourth is derived from a property of the reference's clock
and the run's event count with no reference to what the two sides actually produced. All of them
are recomputed from the case's own parameters in `tests/test_cases.cpp`, where a later edit to any
of them has to survive the same arithmetic.

What was NOT done, and would have been the dishonest version of this case: the first comparison
missed by 276 ms against a 1e-5 s band. Widening the band to 1 s would have turned that into a
pass in one line of code. Instead the three causes were found and two of them were defects of
ours.

## The numbers, and the verdict

Ten paired seeds on each side, window [0.5, 15) s, `level` 0.95. **8 pass, 0 fail,
0 inconclusive, 0 without reference.** Our ten runs give the same number to the last bit for
every statistic; the reference's do too except for the two times.

Eight *comparisons*, and - said plainly, because the headline is what gets quoted - **six
independent quantities**. The window throughput is reduced from the same samples as the client's
byte sum on both sides (both models write the byte count and then a 0.0 into the rate statistic),
so it is that sum divided by 14.5 s and cannot fail on its own; it is a formatting check, and a
useful one, but not a second measurement. The two byte sums are the same 584008 bytes counted at
the two ends, which is this case's losslessness statement rather than two findings. The six are:
the byte stream, the segment count, the highest sequence number, the peak congestion window, the
TCP-level duration and the response time.

| statistic | reduction | reference (10 runs) | ours | difference | band | verdict |
|---|---|---|---|---|---|---|
| `client.tcp` `TCP.Traffic Received (bytes)` | sum | 584008 | 584008 | 0, bit-identical | 0.5 | pass (exact branch) |
| `client.tcp` `TCP.Traffic Received (bytes/sec)` | sum/time | 40276.413793103449 | 40276.413793103449 | 0, bit-identical | 1e-6 + 1e-9 rel | pass (exact branch) |
| `server.tcp` `TCP.Load (bytes)` | sum | 584008 | 584008 | 0, bit-identical | 0.5 | pass (exact branch) |
| `server.tcp` `TCP Connection.Sent Segment Sequence Number` | count | 405 | 405 | 0, bit-identical | 0.5 | pass (exact branch) |
| `server.tcp` `TCP Connection.Sent Segment Sequence Number` | max | 840360 | 840360 | 0, bit-identical | 0.5 | pass (exact branch) |
| `server.tcp` `TCP Connection.Congestion Window Size (bytes)` | max | 70622 | 70622 | 0, bit-identical | 0.5 | pass (exact branch) |
| `(global)` `TCP.Delay (sec)` | max | 4.9649520000000376 s | 4.9649520000000003 s | 3.73e-14 s, -7.5e-15 rel | 1e-10 s | pass (TOST, p = 2.0e-49) |
| `client.app` the transfer's response time | mean | 5.6807449998710746 s | 5.6807439999999998 s | 1.00e-6 s, -1.8e-7 rel | 1e-5 s | pass (TOST, p = 6.5e-21) |

The derivations, and which of these are closed forms:

| statistic | where our expected value comes from |
|---|---|
| the two byte counts | `file_bytes + close_confirm_bytes` = 584008, exact arithmetic |
| the window throughput | 584008 / (15 - 0.5) s, exact; the throughput **of the window**, not of the connection |
| the segment count | a closed form, 405 = 1 SYN-ACK + 1 standalone ACK of the request + 401 data segments + 1 FIN + 1 segment acknowledging the client's FIN (which is the server's FIN again, not a pure ACK - see the highest sequence number below and issue 16); the standalone ACK follows from the server's 0.584 s service time outlasting the 0.200 s delayed-ACK clock tick |
| the highest sequence number | no closed form, and the reason is worth reading: 840360 = 256351 + 584008 + 1 is exact arithmetic except for 256351, which is the initial sequence number - the model's 250 kHz sequence clock sampled when the connection is created, identical on both sides but not fixed by this case's parameters. The exact part, `max - min` = 584009 (the stream plus the SYN, and **not** one more for the FIN), is checked against the capture in `test_cases.cpp` |
| the window peak | no closed form; compared against the reference simulator alone |
| the TCP-level duration | no closed form; inside the bound [4.84784, 5.097568] s that `analytic.ref` derives from the serialisation floor and the slow-start ramp |
| the response time | no closed form; inside the bound [5.562504, 5.962232] s, which is the same bound plus the exact pre-transfer term 0.664664 s and a loose close term |

`sim/modules/validate/tests/test_cases.cpp` recomputes every analytic value from the case's own
parameters, recomputes both bounds and checks that the **captured** numbers lie inside them (so a
capture of the wrong scenario is caught rather than believed), checks that the statistics *without*
an analytic value are exactly the ones the reference file says have no closed form, checks the two
bands against the quantities they are sized from, and pins the case's divisibility invariants and
every reference-side pattern.

The verdict rests on four quantities being bit-identical across two independently written
simulators and two that differ by amounts with a named cause. It establishes the send path - the
handshake, segmentation into 1460-byte segments, the delayed-ACK clock, slow start from 2 x MSS
through `ssthresh` = 65535 into congestion avoidance, the receive-window limit and the graceful
close - and it establishes nothing about loss recovery, because nothing is lost here. That is the
next case.

And one thing it established the hard way, worth keeping at the end of this file: **the case
passed 7/0 with a disagreement inside one of the seven statistics it compared.** The reduction
chosen for the sequence-number series was `count`, the only one of its reductions that cannot
see a sequence number; the notes then claimed the series agreed, on the evidence of two samples
out of 405. An independent review regenerated the reference scenario, re-ran a seed and read the
series. What that costs to avoid next time is one line per case: for every compared series, ask
which property of it the chosen reduction cannot see, and compare a second reduction that can.
