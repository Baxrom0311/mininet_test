# Case notes: `udp-app-throughput`

The case itself is **data in code** (`sim/modules/validate/src/case_udp_app_throughput.cpp`),
because the harness reads a `ValidationCase` and nothing else; this file is the long form of its
justification, which does not fit in a comment, plus the recipe for the reference side.

## What the case is

One application's traffic carried end to end by UDP over IP across a router. A
video-conferencing application on `client` sends a constant 1000-byte frame every 100 ms to a peer
application on `server`, two hops away:

```
client                        router                         server
  application (gna_clsvr_mgr + gna_video_calling_mgr)          application (+ gna_video_called_mgr)
  tpal        (tpal_v3)                                        tpal
  udp         (rip_udp_v3)                                     udp
  ip_encap    (ip_encap_v4)   ip_encap (ip_encap_v4)           ip_encap
  ip          (ip_dispatch)   ip       (ip_dispatch,           ip
                                        Central Processing)
       \__________ 184.32 us ________/ \________ 184.32 us ________/
```

It is the first case in which the whole stack above the link is in the path. `eth-coax-bus-csmacd`
validated one MAC on one shared medium; this one validates everything that sits on top of a link:
the application layer's frame geometry and its rate statistics, TPAL's session machinery, UDP's
header and its own traffic statistics, the protocol multiplexer, and IP forwarding through a router
with a finite forwarding rate.

Runner: `udp-app-throughput` in `sim/modules/validate/src/case_udp_app_throughput.cpp`.

## Why the application is video conferencing

It is the only standard application of the reference's application framework that is **deterministic
in both dimensions a traffic source has**: `Frame Interarrival Time Information` and
`Frame Size Information` are distribution attributes that accept `constant (x)`, and the model draws
one outcome of each per frame. Every other standard application is stochastic by construction
(exponential inter-request times, normal file sizes, talk-spurt/silence voice), so a comparison
would be dominated by two different random streams - which the case brief forbids - and no number
could be exact.

It is also one of only two standard applications whose transport is **UDP by default**
(`Video Conferencing Transport` and `Voice Transport` = UDP, every other type TCP;
`sim/docs/spec-udp-apps.md` 7.3). The two sides reach that transport differently and it is worth
being exact about which: **our** side writes it explicitly
(`apps::write_transport_protocol(..., AppKind::Video, "udp")`), the **reference** side sets no
transport attribute at all and takes the default - which the same measurement says is `udp` for
this application type. So the transport corresponds in effect, and on the reference side the case
also depends on that default being what it was measured to be.

What it costs: the application carries a SETUP/CONNECT handshake before the first frame
(64 bits out, 512 bits back, `sim/docs/spec-udp-apps.md` 10.2), so the first frame leaves about
0.8 ms after the profile's start time rather than exactly at it. That is why the measurement window
starts 9.5 s later, and why **no compared number depends on when the first frame left** - see "Why
the signalling round trip cannot move a number" below.

## Why one direction and not two

Video conferencing is natively bidirectional: the called party mirrors the calling party using the
*incoming* stream parameters. The reverse stream is switched off here, and the reason is not
simplicity:

* a bidirectional stream of the same frames would put a frame in each direction of the same link at
  nearly the same instant. Whether the two interfere depends on whether the reference's Ethernet MAC
  runs the link in full duplex, which is a property of the MAC and the link model and **not** a
  property of anything this case is about. In half duplex the two frames would collide, back off by
  a random number of slot times and the end-to-end delay would stop being a single value;
* with one direction every compared number is exact, which is what makes a disagreement a modelling
  difference rather than noise.

**How it is switched off matters, and the obvious way is wrong.** MEASURED in the installed video
application's own configuration parser: it decides whether the application is defined at all by
comparing *both* frame-size strings against the exact text of a zero constant, and treats the whole
application as undefined if *either* of them matches. (The condition itself is the reference's
source and stays outside this repository, quoted in `~/netlab-oracles/opnet/ema/README.md`.) So an
incoming frame size of zero would have defined no application at all, and the scenario would
have run with no traffic and no error. The reverse stream is therefore switched off by making its
**interarrival** longer than any run (`constant (1e+06)`) while leaving its frame size at the same
1000 bytes as the forward stream. The called party then sends exactly one frame when the session is
established, 9.5 s before the window opens, and never again. Both sides are configured the same way,
so both take the ordinary "a constant distribution" code path rather than a symbol's special case.

Our side used to write `constant (0)` there while the reference generator wrote
`constant (1000)` - a real non-correspondence, found by this case's review and fixed on 2026-12-10
in `udp_app_video_definition()`, which now builds both frame sizes from the same `frame_bytes`.
It cost no compared number: measured on seed 17001, every one of the nine, and every reduction
`run-stats` prints for all 83 statistics of the run, is bit-identical before and after, and the run
executes exactly the same events (10036 of them then; setting the profile `Duration` explicitly -
see the `duration_s` row below - later took that to 10028, which is what the current tree prints).
Two reasons for the zero cost, worth stating because they are what makes the reverse frame harmless
in the first place: it arrives 9.5 s before the window opens, and our hops are constant delays, so
its size does not even move its own arrival instant - on the reference side it serialises on the MAC
and does. The latent part mattered more than the number: our own parser has no zero-frame-size rule
(issue **A-V1** in `sim/docs/apps.md`), so the scenario ran happily with a zero where the reference
would have defined no application at all. `tests/test_udp_app_case.cpp` now pins both frame-size
strings and the rule.

## Every parameter, and why it has that value

| parameter | value | why |
|---|---|---|
| `frame_bytes` | 1000 | one TPAL segment (the default `Application: Segment Size` is 64000 bits = 8000 bytes), so one UDP datagram and one IP datagram of 1028 bytes - under the 1500-byte MTU, so IP does not fragment either. Segmentation and fragmentation are both real mechanisms and both are *deliberately* out of this case: each would add a layer of arithmetic between the application's number and the wire's, and the case would stop being able to say which layer a disagreement came from. The runner refuses the case if either limit is crossed. |
| `frame_interval_s` | 0.1 | the reference's own `10 frames/sec` symbol value, i.e. `constant (0.1)`. 10 frames/s of 8432 wire bits is 0.084 % of the link, so nothing ever queues anywhere and the delay has no random part. |
| `link_rate_bps` | 1e8 | a `100BaseT` link, the rate its shipped link model declares. 10 Mbit/s would have worked too; 100 Mbit/s keeps the transmission term (84.32 us) smaller than the propagation term, so the two are separable in the arithmetic. |
| `link_delay_s` | 1e-4 | the link's `delay` attribute, set to a number instead of left at the shipped `Distance Based` symbol. It is 2.4x the transmission time, so a scenario in which the attribute had been ignored would read 188.64 us instead of 388.64 us - a factor of two, not a rounding difference. That makes the parameter self-checking. |
| `router_forward_pps` | 50000 | **MEASURED**, not chosen: `Datagram Forwarding Rate` of the reference's `ethernet2_gtwy_adv` is 50000 packets/s with `Processing Scheme` = Central Processing, while `ethernet_wkstn_adv` and `ethernet_server_adv` both declare `Infinity` (Efficiency Mode, no CPU delay). Our three nodes are configured with exactly those two values, so the 20 us the router adds is a *modelled* quantity on both sides. Reading the defaults out of the installed node models was the cheap half of this case: guessing them would have put a 20 us error on a 388.64 us quantity and left it looking like a 5 % modelling disagreement. |
| `udp_header_bytes` / `ip_header_bytes` / `mac_overhead_bits` | 8 / 20 / 208 | not assumptions but compared quantities (see below). The 208-bit MAC overhead with the 64-bit preamble inside it is the number `eth-coax-bus-csmacd` already pinned against the reference simulator. |
| `start_s` | 0.5 | the profile's `Start Time`. Late enough that every layer has initialised, early enough that the warm-up still clears the transient. |
| `duration_s` / `warmup_s` | 100.005 / 10.005 | the window `[10.005, 100.005)` is 90 s = exactly 900 frame intervals, so every sum is exact, and **both ends are offset by 5 ms off the write instants**. That is the rule `eth-coax-bus-csmacd` had to learn the hard way (`sim/docs/validation.md` section 6, "The window edge"): a window edge on a write instant is the one place where a few picoseconds of the reference converter's own clock drift decide a whole sample, and 25.6 % of the write instants measured in that capture drift far enough to lose theirs. Here the nearest write instant is 4.2 ms from either edge - eight orders of magnitude outside the measured drift envelope. MEASURED in the capture: the reference's writes are at 0.50047039999999998 + k * 0.1 s, the window holds exactly 900 of them (the first at 10.100470399999981 s, the last at 100.00047039999859 s), and the nearest write to either edge is **4.5296 ms** away. On OUR side the frame writes keep the same margin, but until the profile's `Duration` was set explicitly (2026-12-10) the profile's own death at the end of the simulation wrote its last samples at exactly t = 100.005 s - on the window's upper edge, which the half-open window excludes and which is the one place this row says nothing should be written. Measured: no window reduction changed when those writes moved, but the edge is now clear on both sides. |
| `Server Address` (reference side only) | `server` | the reference matches the host name an application asks for against the *TPAL address* of each registered service, and that address defaults to the node's hierarchical name. Without this the client's first OPEN fails and the whole scenario runs silently empty (see below). Our side has no equivalent parameter: the harness's transport bridge is given the (TPAL address -> IPv4) book directly. Zero cost - no compared number is a function of a name. |
| `IP Dynamic Routing Protocol` (reference side only) | `None` | our scenario has no dynamic routing protocol, the reference's router runs one by default, and its updates are counted by the host's UDP before being discarded. MEASURED cost of leaving it on: `server.udp UDP.Traffic Received (Bytes/Sec)` reads 10080.577777777778 instead of 10080. See "The one parameter the capture itself forced" below. |
| `seeds` | 1, 9001, 17001, ..., 73001 | ten widely separated seeds, the same list `eth-coax-bus-csmacd` uses and the same list the reference side is captured over, so the samples are paired. The operating point is deterministic, so they are there to *prove* that (all ten come out bit-identical) rather than to average anything. Measured: standard deviation 0 on every one of the nine statistics. |
| `partitions` / `threads` | 2 / 2 | three nodes, so two partitions are really occupied and both links cross the boundary; the 184.32 us hop latency is the lookahead. `netlab-validate determinism udp-app-throughput` reports **bit-identical numbers over 6 effective configurations** (1p/1t, 1p/2t, 2p/1t, 2p/2t, 2p/4t, 2p/8t); the seventh requested configuration (4 partitions) collapses onto 2p, because three nodes cannot occupy four partitions. |

## The one parameter that cannot be made to correspond, and what it costs

**Our side joins the three `ip` modules with pure-delay streams; the reference carries the datagram
over an Ethernet MAC on a 100BaseT link.** There is no way around it today: our `ip` module has no
lower-layer interface to the `ethernet` module (no module in the tree depends on both, and building
that interface is a protocol-integration job, not a validation one), so a link in our scenario is a
stream with a delay.

What we do about it, and why it is a declared difference rather than a fitted constant:

* the per-hop delay our side uses is **derived** from the frame geometry -
  `(1000 + 8 + 20) * 8 + 208 = 8432` bits at 1e8 plus the link's own 1e-4 s = 184.32 us - and it was
  written down **before** the reference side was built, not read off a capture. If our UDP or IP
  header size disagreed with theirs, the number would be wrong and the delay comparison would fail;
* for a **constant** frame size a pure delay and a serialising MAC are the same number, so the
  substitution is exact at this operating point and only at this operating point. The runner refuses
  the case if a hop no longer clears within one frame interval.

**What it costs, precisely: this case cannot catch a link-model error.** If our Ethernet MAC
mis-counted the preamble, or our link pipeline dropped the propagation term, this case would not
notice - it has no MAC and no link in it. That is what `eth-coax-bus-csmacd` is for, and it already
covers exactly those two: it pins the 208-bit frame overhead and the tap-to-tap propagation against
the reference simulator to the last bit the arithmetic allows.

**And there is one instant in the run where the substitution is visibly not exact**, which is worth
recording because it is the only place the capture shows it: at session establishment the called
party sends its CONNECT and its single reverse frame in the same event, so on the reference side two
frames meet on the same link and the second waits for the first, while our constant-delay hop
carries both without interference. Measured, in the capture: that reverse frame's end-to-end delay
is 0.00039904000000013 s, 10.4 us above the steady-state 388.64 us; ours is the steady-state value.
The obvious candidate for the 10.4 us is exactly that serialisation, but the arithmetic does not
close - a 944-bit CONNECT frame would cost 9.44 us - so the mechanism is left open rather than
asserted. It costs no compared number: the instant is 9.5 s before the window, and the only
compared statistic that sees it (the global delay) excludes it. In the window nothing ever meets
anything, which is the operating point the substitution was argued for.

**What it still catches** is everything the case is actually about, because the three rate
statistics are layered on purpose:

| layer | number | what it pins |
|---|---|---|
| application | 10000 bytes/s | the frame the application produced |
| TPAL session | 10000 bytes/s | that the frame reached the transport whole - one segment, not three |
| UDP | 10080 bytes/s | the UDP header, as the difference from the two above: exactly 8 bytes per frame |

and the end-to-end delay is 2 x 84.32 us of transmission, which is a function of the IP header as
well: a 20-byte IP header is 1.6 us per hop at 100 Mbit/s, 3.2 us end to end, **four orders of
magnitude above the 3e-14 s band**. So an IP header size error is a hard failure of the delay
comparison, and a UDP header size error is a hard failure of both the delay and the UDP rate.

One more layer makes the delay attributable rather than merely right: `UDP.Session Delay (sec)` on
the receiving `tpal` module is the same 388.64 us. TPAL stamps its wrapper packet in the same event
in which the application stamps the frame, and reads it in the same event in which it delivers the
frame up, so if the two numbers differed the application layer itself would be holding the frame.

## Why the signalling round trip cannot move a number

The first frame leaves at `0.5 s + one SETUP/CONNECT round trip`, and that round trip is a modelled
quantity that the two simulators need not agree on to the picosecond. None of the nine numbers
depends on it:

* every **rate** is a count over a fixed window divided by the window length. The writes are at
  `t0 + k * 0.1 s` for some `t0` near 0.5008 s, and a half-open window of exactly 900 intervals holds
  exactly 900 of them for *any* `t0` whose offset is not within picoseconds of the window edge's own
  offset (0.005 s mod 0.1 s). The margin is 4.2 ms by construction and 4.5296 ms as measured, and the window holds 900 writes on both sides;
* every **delay** is a constant per sample, so a window mean of 900 or 899 of them is the same
  number.

So a disagreement about the handshake timing shows up as nothing at all here. It is a real thing to
compare and it belongs in a case of its own.

## The nine numbers

| statistic | reduction | value | derivation |
|---|---|---|---|
| `(global)` `Video Conferencing.Packet End-to-End Delay (sec)` | mean | 388.64 us | `2 * (8432/1e8 + 1e-4) + 1/50000`. Registered `OPC_STAT_GLOBAL` as well as locally by both video managers under the same name, so it carries no node path in an export. |
| `server.application` `Video Conferencing.Traffic Received (bytes/sec)` | sum/time | 10000 | `frame_bytes / interval`; the statistic counts the complete reassembled application frame. |
| `server.application` `Video Conferencing.Traffic Received (packets/sec)` | sum/time | 10 | `1 / interval`, one sample per frame. |
| `client.application` `Video Conferencing.Traffic Sent (bytes/sec)` | sum/time | 10000 | paired with the received number: nothing is lost and nothing is duplicated across the router. |
| `client.application` `Video Conferencing.Traffic Sent (packets/sec)` | sum/time | 10 | |
| `client.udp` `UDP.Traffic Sent (Bytes/Sec)` | sum/time | 10080 | `(frame_bytes + 8) / interval`. Note the capitals: the reference spells the UDP statistics `Packets/Sec` / `Bytes/Sec` and the application ones `packets/sec` / `bytes/sec`, and a case that spelled either the other way would match nothing in a real export. `tests/test_udp_app_case.cpp` pins both spellings. |
| `server.udp` `UDP.Traffic Received (Bytes/Sec)` | sum/time | 10080 | the same, on the far side of the router. |
| `client.tpal` `UDP.Session Send Rate (bytes/sec)` | sum/time | 10000 | one sample per application packet handed to UDP, counting the application packet. Equal to the application's own rate *only* because the frame is not segmented. |
| `server.tpal` `UDP.Session Delay (sec)` | mean | 388.64 us | TPAL-to-TPAL latency; see above. |

`sim/modules/validate/tests/test_udp_app_case.cpp` recomputes all nine from the case's own
parameters and checks the checked-in `analytic.ref` against them, so the file cannot drift away from
its stated derivation.

### How many independent quantities those nine really are

Nine statistics, but not nine independent facts, and the case should not be read as claiming so.
Three of the nine are arithmetic images of another: the two packet rates are the byte rates divided
by `frame_bytes`, and `server.tpal UDP.Session Delay` is the end-to-end delay measured one layer
down (it is the same number by construction, which is exactly why it is worth comparing - a
difference between the two would locate the holding layer). Counting what can move independently of
the rest: the **frame rate** (one quantity, in four spellings on two nodes and two layers), the
**UDP datagram size** (the 80 bytes/s by which the UDP rates exceed the application's), the
**end-to-end delay**, and the **agreement between the sending and the receiving side** (nothing
lost, nothing duplicated across the router, which is a real statement even though both sides read
10000). So: four independent quantities, cross-checked nine ways, over ten paired seeds. The value
of the layering is not the count - it is that the three rates differ from each other by exactly the
header sizes the delay arithmetic assumes, so a header-size error cannot pass as a delay error.

### What is not compared, and why

The reverse-direction statistics - `client.udp UDP.Traffic Received`, `server.udp UDP.Traffic
Sent`, `client.application Video Conferencing.Traffic Received`, `client.tpal`'s receive rates - are
not in the nine, and the reason is the reference side: the probe list carries one global probe and
eight node probes, so the reference writes no data for them at all and there is nothing to compare
against. On our side they are **not** empty, which is worth stating precisely because the obvious
assumption is wrong: MEASURED (`run-stats --seed 17001`), `client.udp UDP.Traffic Received
(Bytes/Sec)` and `(Packets/Sec)` carry four samples each, all between t = 0.50077728 s and
0.50079728 s - the CONNECT and the called party's single reverse frame. (Since 2026-12-12 each is
five ROWS: every object-attached statistic opens its series with one row at `t = 0` carrying no
value, which `run-stats` counts and `reduce` does not - `sim/docs/validation.md` section 22. The
four samples are unchanged.) They have no sample inside `[10.005, 100.005)`, so comparing them would
be an empty-window refusal rather than a 0-vs-0 agreement. Comparing the reverse direction properly needs the reverse stream switched on, which is
a different case for the reason in "Why one direction and not two".

### The bands, sized before the comparison was looked at

* the seven rates: `max(1e-6, 1e-12 * |reference|)`. The quantity is a sum of 900 identical doubles
  divided by 90, which is exact in binary, so the band is numerical noise only. For scale, **one
  frame more or less in the window would move the byte rate by 11.1** - seven orders of magnitude
  outside the band - so the band refuses any difference that could possibly be a model.
* the two delays: `3e-14 s` absolute, no relative term. This is the `2 * ulp(duration_s)` bound
  `eth-coax-bus-csmacd` argued and `sim/docs/validation.md` section 6 derives: a simulator that
  forms the delay as the difference of two absolute simulation times held as **doubles** lands each
  sample on the double grid at its own instant, so a sample carries up to `ulp(t)` and a window mean
  up to `ulp(duration)`. That is the reference's arithmetic; for our side the bound is conservative,
  because our times are int64 picoseconds (`SimTime`) converted to a double once. The measurement
  says exactly that: the reference's mean is 5.27909e-15 s off the closed form and ours
  3.41524e-18 s, three orders of magnitude apart. The band has to cover the looser of the two, and
  one bound for both sides is also what keeps it independent of which side is which. `tests/test_udp_app_case.cpp` checks the declared band
  against `2 * ulp(duration_s)` so it cannot be left behind by a duration change, and also checks
  that it stays below 1e-12 s - our own time grid - so it can never accept a difference that *is* a
  model. Against the smallest modelling difference this case could make (one byte of header, 80 ns
  per hop) the band has six orders of magnitude of margin.

## Why there is no `.nlm`

The same reason as `eth-coax-bus-csmacd` and `mm1-queue`: the `.nlm` model format carries a
`netmodel` network, and has no representation for a `process::Network` of FSM-table process models.
Nothing about the case definition would change if it grew one.

## The `udp` transport under TPAL, and what it is

`sim/modules/validate/src/udp_app_bridge.{hpp,cpp}` is the transport interface child
(`tpal_intf_udp_v3`'s job) that carries a TPAL session's packets over the `udp` module's UDP
process. It exists because the two modules each own a `tpal_v3`: the `apps` module's TPAL has one
built-in transport, `ddp`, and the `udp` module's TPAL has its own `tpal_intf_udp_v3` written against
its own copy. Reconciling them is an open design item (`sim/docs/apps.md` "Transport", item 12 of
`sim/docs/spec-udp-apps.md` section 21) and is deliberately not done inside a validation case; the
bridge is the smallest thing that lets the two real model stacks be driven together, through the
plug point `apps::tpal::TpalTransport` exists for. When the modules reconcile, the file is deleted
and the case keeps its numbers.

**Two declared differences from the reference's own interface child**, neither of them visible in a
compared statistic:

1. the (TPAL address -> IPv4 address) binding is supplied by the scenario as read-only data, instead
   of being looked up in a simulation-wide TPAL address table during the run. The harness knows both
   sides of that binding, and a registry written during the run is exactly the determinism hazard
   `sim/docs/udp.md` describes;
2. the reference's interface child keeps a session record of its own beside TPAL's; ours does not,
   because TPAL's record already carries everything the datagram needs. The reference's duplicate
   record is observable only through `UDP.Number of Sessions over UDP` at a failed open, which this
   case does not compare and the `udp` module's own tests already pin.

Three things about the netlab scenario are worth writing down because each cost a debugging round:

* **module creation order is part of the node model, and it is not the order of the layers.** A
  module's events at one simulation instant are ordered by its objid, so `udp` must be created
  before `application`: the application manager's t = 0 self interrupt opens the server's passive
  session and forces a CREATE_PORT at UDP, and with `application` created first UDP was still in its
  `init` state, answered "no transition for this interrupt", bound no port and the whole scenario ran
  41 events. Every layer reported success.
* **a host reaches anything off its own subnet through `Default Route` and nothing else.** The
  forwarding core of a non-gateway node never consults the route table (`spec-ip-icmp.md` section 9),
  so the static default route this case first configured was installed and then ignored, and every
  datagram was dropped as "no route to destination host".
* **`op_ici_install` takes a copy**, so UDP's `status` answer has to be read back out of the
  *installed* ICI and not out of the local object - which is how the `udp` module's own interface
  child does it. Reading the local one made every open fail silently.

## The reference side

Built by **program**, never in the GUI: `nludp.em.c` in `~/netlab-oracles/opnet/ema/` (outside this
repository, with the reference tooling), following the recipe in `sim/docs/validation.md`
section 13. The invocation is

```
nludp.dev32.i0.em.x NLUDP-vconf 1e8 1e-4 1000 0.1 0.5
```

(base name, link rate bps, link delay s, frame BYTES, frame interval s, profile start s) and it
writes both `NLUDP-vconf.nt.m` and the probe list `NLUDP-vconf.pb.m` straight into the simulator's
model directory. What the scenario is, numerically:

* a subnet `net` holding `client` (`ethernet_wkstn_adv`), `router` (`ethernet2_gtwy_adv`) and
  `server` (`ethernet_server_adv`), plus an `Application Config` node and a `Profile Config` node;
* two `100BaseT` duplex links, `client.hub_tx_0_0`/`hub_rx_0_0` to `router.hub_tx_0_0`/`hub_rx_0_0`
  and `router.hub_tx_1_0`/`hub_rx_1_0` to `server.hub_tx_0_0`/`hub_rx_0_0`, each with `data rate`
  1e8 and `delay` **1e-4 s** instead of the shipped `Distance Based` symbol;
* one application definition `nludp_video` of type Video Conferencing with
  `Frame Interarrival Time Information` {Incoming `constant (1e+06)`, Outgoing `constant (0.1)`} and
  `Frame Size Information` {Incoming `constant (1000)`, Outgoing `constant (1000)`} **bytes**,
  `Symbolic Destination Name` `Video Destination`, `Type of Service` 0, `Traffic Mix` 0 and RSVP
  disabled. Every one of those fields is set because every one is read unconditionally by the
  installed parser;
* one profile `nludp_profile` with that one application, `Operation Mode` 2 (Simultaneous),
  `Start Time` `constant (0.5)`, application `Start Time Offset` `constant (0)`, both `Duration`
  fields `constant (1e+06)` (longer than any run, so neither side depends on how the
  `End of Simulation` symbol is resolved) and `Repeatability` {`Number of Repetitions`
  `constant (0)`, `Repetition Pattern` 0 (Serial), `Inter-repetition Time` `constant (0)`};
* on the client, `Application: Supported Profiles` = {`nludp_profile`, `Traffic Type` 100} and
  `Application: Destination Preferences` mapping `Video Destination` for application `nludp_video`
  to the actual name `server` with selection weight 1; on the server,
  `Application: Supported Services` = {`nludp_video`, Enabled, Processing Speed 1e6,
  Overhead 1e-6, Selection Weight 10, Type of Service "As Requested by Client"};
* **the IP addresses are left auto-assigned on the reference side** and are ours on our side
  (10.0.1.2 / 10.0.1.1 - 10.0.2.1 / 10.0.2.2 with the hosts' `Default Route` pointing at the
  router). Addresses are a declared non-correspondence with zero cost: no compared statistic is a
  function of an address, and both scenarios have the same two-subnets-one-router shape. Both sides
  therefore need no routing protocol - the router has both subnets directly connected;
* a probe list of the same base name with one global probe (`Video Conferencing` /
  `Packet End-to-End Delay (sec)`) and eight node probes on the modules `application`, `udp` and
  `tpal`, every probe at `capture mode "normal"` so that the export is the raw sample series and
  reduces with exactly our own arithmetic.

The hierarchical name of a probe-collected local statistic is
`<subnet>.<node>.<module>.<group>.<statistic>` when the probe names a module (MEASURED 2026-12-10,
`sim/docs/validation.md` section 13), which is why the eight patterns carry `.application.`,
`.udp.` and `.tpal.`. Writing a pattern without the module is the one mistake that makes it match
nothing, and `build_reference` refuses an export in which a mapping matches nothing, so a wrong
guess is a named error rather than a silent zero.

### Status of the capture: done, 10 seeds, nine numbers, all pass

`sim/validation/reference/udp-app-throughput/opnet.ref` holds the reference simulator's own
numbers, captured 2026-12-10 from `NLUDP-vconf` over the ten seeds the case runs, and
`netlab-validate run udp-app-throughput` reports **9 pass, 0 fail** against them. Re-deriving them
from the staged text needs no VM (`netlab-validate parse-export --case udp-app-throughput --out
<file> <staging files>`); the staged text is
`~/netlab-oracles/opnet/ema/refroot/udp-app-throughput/staging/`, and the capture itself is
`~/netlab-oracles/opnet/ema/src/nludp_capture.sh run|stage|clean`, which does all ten seeds and all
hundred conversions in ONE VM batch because the VM is shared with the other agents of this sweep.

| statistic | theory | them | us | difference | band |
|---|---|---|---|---|---|
| `Video Conferencing.Packet End-to-End Delay (sec)` mean | 0.00038864000000000005 | 0.00038864000000527914 | 0.00038863999999999663 | -5.2825e-15 s | 3e-14 s |
| `server.tpal UDP.Session Delay (sec)` mean | 0.00038864000000000005 | 0.00038864000000527914 | 0.00038863999999999663 | -5.2825e-15 s | 3e-14 s |
| `server.application Video Conferencing.Traffic Received (bytes/sec)` | 10000 | 10000 | 10000 | 0 | 1e-6 |
| `server.application Video Conferencing.Traffic Received (packets/sec)` | 10 | 10 | 10 | 0 | 1e-6 |
| `client.application Video Conferencing.Traffic Sent (bytes/sec)` | 10000 | 10000 | 10000 | 0 | 1e-6 |
| `client.application Video Conferencing.Traffic Sent (packets/sec)` | 10 | 10 | 10 | 0 | 1e-6 |
| `client.udp UDP.Traffic Sent (Bytes/Sec)` | 10080 | 10080 | 10080 | 0 | 1e-6 |
| `server.udp UDP.Traffic Received (Bytes/Sec)` | 10080 | 10080 | 10080 | 0 | 1e-6 |
| `client.tpal UDP.Session Send Rate (bytes/sec)` | 10000 | 10000 | 10000 | 0 | 1e-6 |

The `theory` column is the closed form as a double, `them` the capture and `us` what our own
simulator prints (`netlab-validate run-stats udp-app-throughput --seed 17001`, mean of the same
window); `difference` is ours minus theirs, which is the number the harness reports.

Seven of the nine - every rate - are *exactly* equal as doubles on all three sides. Neither delay
is exactly the closed form: the reference's mean is 5.27909e-15 s above it and ours
3.41524e-18 s below it, so the two differ by 5.2825e-15 s against a 3e-14 s band. Both deviations
are the same double-grid artefact the band was sized for before any of this was captured, three
orders of magnitude apart only because their time grids are: ours lands a sample on the picosecond
grid (`SimTime`, int64 ps) and converts once, theirs carries each absolute instant as a double. The
non-zero mean of our own `Video Conferencing.Packet Delay Variation`, 2.0e-21, is the same artefact
seen directly - our samples are not all one double either. the reference's 900 in-window samples take
exactly **three** distinct values - 0.00038863999999705 (219 of them), 0.00038864000000416 (320)
and 0.00038864000001126 (361) - spanning 1.4209987e-14 s, which is `ulp(100 s)` to seven figures,
and the window mean is their weighted average. The band is `2 * ulp(duration_s)` = 3e-14 s.

Standard deviation is **0 on every statistic on both sides** over the ten seeds, so the comparison takes the harness's exact branch rather than a statistical test:
at a deterministic operating point an interval test has nothing to work with and the question is
only whether the two numbers differ by more than the band. What the ten seeds therefore buy is
**not** a confidence interval, and the case claims none: they are ten replications that come out
bit-identical, which is evidence of determinism and of nothing else. The one thing that could
make sd = 0 worthless - a seed that never reaches the other simulator's random streams at all -
is ruled out by measurement rather than assumed: in the capture with the router's default
routing protocol left on, the same ten seeds move its first update over a 4.6 s span
(5.051 s to 9.693 s, one instant per seed), so the seed does reach that side's generators. With
the protocol off there is nothing random left in the scenario for it to reach.

Nothing was tuned to reach this. **Our side did not change at all** once the reference side
existed: all nine of our numbers, the bands and the seed list were committed before the reference
scenario produced a single sample (commit "feat(validate): case udp-app-throughput, netlab side"),
and they are the numbers compared here. The reference side changed once, for the reason in the next
section, and that change is a parameter of the scenario rather than of either model.

### The one parameter the capture itself forced: the router's routing protocol

MEASURED, in the first complete ten-seed capture: the reference's router runs its default dynamic
routing protocol, and the protocol's updates travel to the hosts over UDP. The host's UDP module
counts a received datagram **before** it checks whether anything is bound to the port, so each
update is counted and then discarded with a log entry. Over the window exactly one such update
landed in every one of the ten seeds - and the instant is **seed-dependent**, which is worth
knowing because it is the only thing in this scenario that is: the first update is at 5.051 s
(seed 73001) to 9.693 s (seed 33001) and the second exactly 30 s later, so the second is inside
`[10.005, 100.005)` in all ten and the first is inside the warm-up in all ten. One in-window
update per seed, so the contaminated number is the *same* in all ten:

```
server.udp UDP.Traffic Received (Bytes/Sec)   10080.577777777778   instead of   10080
                                              = (900 * 1008 + 52) / 90
```

52 bytes = a 44-byte routing update plus the 8-byte UDP header. The other eight statistics were
untouched: the datagram never reaches an application, so the application and TPAL statistics do not
see it, and the client sends nothing extra.

Our scenario has **no dynamic routing protocol at all** - the router has both subnets directly
connected and the hosts reach each other through their default route - so the two scenarios did not
correspond on this parameter, and the 0.5778 bytes/s was a scenario difference pretending to be a
model difference. The capture therefore passes `-"IP Dynamic Routing Protocol" None` to every run,
which is recorded in the `meta command` line of `opnet.ref`. Measured: both `None` and `BGP` leave
the statistic carrying nothing but the application's own 1008-byte datagrams (`BGP` because an
unconfigured BGP has no neighbour to talk to); `None` is the one used.

**The override changes nothing but that one statistic, and that was measured rather than assumed.**
Both ten-seed captures are kept - `~/netlab-oracles/opnet/ema/refroot/udp-app-throughput/staging/`
is the `None` one the reference file comes from and `.../staging-ripdefault/` the one with the
default - so the 0.5778 bytes/s is reproducible from staged text without a VM and the decision can
be re-examined without taking anyone's word for it. Two checks, both repeatable on Linux:

* the raw exports, with the provenance comment lines stripped, differ in **six lines per seed and
  nowhere else**: `Number of values` for `net.server.udp.UDP.Traffic Received (Bytes/Sec)`
  (1996 against 2000) and the two extra update samples, each written as a value-then-zero pair
  (`52` and `0` at the same instant). Every other statistic's series, including both delay series,
  is byte-identical in the two captures;
* re-deriving both reference files with `netlab-validate parse-export --case udp-app-throughput`
  and diffing them (ignoring the `meta` provenance lines) changes **exactly one statistic**,
  `server.udp|UDP.Traffic Received (Bytes/Sec)|sum-per-time`: its `value` line and all ten of its
  per-seed `sample` lines, 11 lines in total. The other eight statistics and both delays agree to
  the last bit.

So the routing protocol never touched the delay. The global end-to-end delay series is the same
997 samples with it and without it, and in particular:

* its FIRST sample is 0.00039904000000013 s at t = 0.50063056 s in **both** captures - 10.4 us
  above the steady-state 388.64 us. The packet left at 0.50023152 s, which is exactly the instant
  the SETUP reached the called party (0.5 s plus the measured 0.00023152 s), so it is the called
  party's single reverse frame. Why that one frame is 10.4 us slower is not isolated here and the
  case claims nothing about it: it sits in the warm-up, and the only compared statistic it could
  touch excludes it;
* over the whole 100 s run the series takes **seven** steady values (361, 320, 240, 40, 20, 10 and
  5 samples) besides that first one, and inside the window only the first three of them occur:
  361 + 320 + 219 = 900.

An earlier version of these notes said the 10.4 us excess came from the routing protocol and that
the `None` run has one single delay value. Both halves are contradicted by the captures this branch
ships; the two bullets above are what they actually say.

### What the capture confirmed about the layers underneath, independently

Two facts our own modules already implement turned up as measurements of the reference, which makes
them confirmations rather than assumptions:

* **a short datagram is padded to the 64-byte minimum Ethernet frame, and the preamble is outside
  that minimum.** The video application's SETUP packet is 8 bytes of payload, so 8 + 8 + 20 = 36
  bytes = 496 bits with the 208-bit MAC overhead - under the minimum. Its measured TPAL session
  delay is 0.00023151999999993 s, and `2 * (576/1e8 + 1e-4) + 1/50000 = 0.00023152`: 576 bits, i.e.
  the 512-bit minimum frame plus the 64-bit preamble. `netlab::ethernet::kMinFrameTotal` is 576 and
  `pad_to_minimum` pads to it.
* **the reference's UDP counts a received datagram before the port lookup.** Our `udp` module
  writes `UDP.Traffic Received (Packets/Sec)` and `(Bytes/Sec)` at the top of its ARRIVE path and
  only then looks the port up (`sim/modules/udp/src/udp.cpp`), which is what the discarded routing
  updates show the reference doing too.

### Capture hygiene

`nludp_capture.sh clean` deletes the ten result containers, their logs and their log directories
from the model directory, which is the only directory the simulator searches and is shared with
every other agent in the VM. Every file this case creates there - the EMA source `NLUDPmk.em.c`,
the scenario `NLUDP-vconf.*`, the probe list, the capture batch `NLUDPcap.bat` and the containers
`NLUDPs<seed>.*` - starts with `NLUDP`.

### Appendix, in the order it happened: what the FIRST run of the reference scenario measured

The scenario loads, compiles and runs - and in its first form it produced **no application
traffic at all**, silently. Recorded here because the diagnosis is the expensive part and the
symptom is easy to mistake for a capture problem:

* a 15 s run (`-probe NLUDP-vconf`) executed **246 events** in total;
* `net.client.application.Video Conferencing.Traffic Sent (bytes/sec)` and `(packets/sec)` have
  **no summary row at all** in a `-vector_header` export, although both are probed. A probed
  statistic that was never *written* still gets a row (`sim/docs/validation.md` section 6), so a
  missing row means the statistic was never **registered**: the client's video calling manager was
  never created, i.e. the client ran no application instance;
* `net.server.application.Video Conferencing.Traffic Received (bytes/sec)`/`(packets/sec)`,
  `net.client.udp.UDP.Traffic Sent (Bytes/Sec)`, `net.client.tpal.UDP.Session Send Rate
  (bytes/sec)`, `net.server.tpal.UDP.Session Delay (sec)` and the global
  `Video Conferencing.Packet End-to-End Delay (sec)` all have a row and **no samples**;
* the only sample written anywhere in the scenario is
  `net.server.udp.UDP.Traffic Received (Bytes/Sec)` = 52 at t = 8.272326959878276 s. That is not
  the application: it is the routing protocol the router runs by default (a 44-byte update plus the
  8-byte UDP header), and it is the one thing that proves the UDP module, the links and IP
  forwarding are all alive while the application layer is not.

The hierarchical names are confirmed by the same export, and they are the five-part form:
`net.server.application.Video Conferencing.Traffic Received (bytes/sec)`, annotation
`application of net.server`; the global statistic is `Video Conferencing.Packet End-to-End Delay
(sec)` with annotation `(global)` and no node path. The nine patterns the case declares therefore
match what the reference writes.

### Appendix: why it produced nothing, and the three facts that cost a run each

All three were MEASURED - by reading the written model back through the reference's own code
generator, and by reading the simulation's own log - not guessed. They are recorded here because
each of them is silent, and because every one of them is a trap any future case that drives the
application framework will hit.

1. **A value whose property type does not match the node model's own attribute definition is
   discarded, and the definition's default takes its place.** No error, no log. `Selection Weight`
   in the `Actual Name` row of `Application: Destination Preferences` is an *integer* (the
   installed client/server manager reads it into an `int`, and its definition's default is the
   symbol `10`); written as a double, it read back as `10` - ours was gone. The *same field name*
   in `Application: Supported Services` is a *double*, because that one is read into a double.
   A field's type belongs to the field, not to the name.
2. **An integer value does survive into a toggle-typed leaf.** `Service Status` is a toggle whose
   default is `Disabled`, and the integer 1 reads back as the symbol `Enabled`. That one looked
   like the bug and was not; it is written down so the next reader does not spend a run on it.
3. **The bug was the destination's name.** The reference's transport-adaptation layer matches the
   host name the application asks for against the *TPAL address* of each registered service, and
   that address defaults to the node's HIERARCHICAL name, not its node name. A destination
   preference naming the node `server` therefore matched nothing: every statistic was registered,
   none was written, the run executed 246 events in 15 s, and the only trace anywhere was one DES
   log entry at the profile's start time: the transport layer could not open a connection to the
   host named `server` for the Video Conferencing application on port 100 over `udp`, and among the
   causes it lists is a server that carries no matching address. (That entry's own wording is the
   reference's and stays outside this repository, quoted in
   `~/netlab-oracles/opnet/ema/README.md`.)

   The fix is the one that log entry itself suggests, and it removes the dependence on a naming
   convention rather than guessing it: the server carries an explicit `Server Address` of
   `server`, which is the promotion of its TPAL module's own address attribute. Our side has no
   equivalent parameter - the address book is given to the harness's transport bridge directly
   (`sim/modules/validate/src/udp_app_bridge.hpp`) - so this is a reference-side-only parameter
   whose only job is to make the two scenarios name the same destination.

**One contamination this diagnosis found, and it is in a compared statistic.** The reference's
router runs its default routing protocol, whose updates reach both hosts over UDP; the host
discards them (nothing is listening on the protocol's port) but the UDP module counts them first.
In the 15 s diagnostic run, `net.server.udp.UDP.Traffic Received (Bytes/Sec)` carries one sample
of **52 bytes at t = 8.272326959878276 s** that is not application traffic. It falls inside the
warm-up, so the compared window `[10.005, 100.005)` is clean *if* no further update is sent - the
installed defaults stop the update chain early (the same `RIP Sim Efficiency` default the
`rip-convergence` case has to switch off to get any updates at all). The capture therefore has to
*check* the exported series for an off-application sample inside the window rather than assume it;
see the capture notes below.
