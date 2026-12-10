# Case notes: `ip-forward-chain`

The case itself is **data in code** (`sim/modules/validate/src/case_ip_forward_chain.cpp`,
declared in `case_ip_forward_chain.hpp` and named in one line of `builtin_cases()`); this file is
the long form of its justification, plus the recipe for the reference side.

## What the case is

A chain of four point-to-point hops and three transit routers,

    h1 --- r1 --- r2 --- r3 --- h2

carrying ONE constant-bit-rate flow from h1 to h2 over static routes. It is the first case that
compares the **IP forwarding path**: the static-route lookup, the TTL decrement, the per-hop
forwarding-CPU service, per-hop losslessness and the accumulation of per-hop delays into an
end-to-end delay.

Our side builds it from the `ip` module's own process models (`ip_dispatch` + `ip_encap_v4`) with a
raw IP traffic generator above `ip_encap` - which is the shape the reference library offers traffic
to IP in without the application/profile framework. Runner: `ip-forward-chain` in
`src/case_ip_forward_chain.cpp` (the case function and its runner live in the same file so that
neither can move without the other). `runner.cpp` gained one line, the runner's registration;
`cases.cpp` gained one include and lost the Pending placeholder this case used to be - the call in
`builtin_cases()` did not have to change at all, because the function kept its name.

Reference side: `nlipchain.em.c` under `~/netlab-oracles/opnet/ema/`, which writes
`NLIP-chain3.nt.m` and `NLIP-chain3.pb.m` straight into the simulator's model directory. Never the
GUI, and never inside this repository.

## Every parameter, and its counterpart on the other side

| parameter | value | ours | theirs | why |
|---|---|---|---|---|
| `routers` | 3 | three `ip_dispatch` nodes between the hosts | three `slip2_gtwy_adv` nodes | the smallest chain in which a router has a router on **both** sides (r2), so the middle hop's statistics are a test of transit rather than of originating or delivering. It also makes the hop count 4, so an off-by-one in the TTL decrement shows as 3 or 5. |
| `link_rate_bps` | 1e6 | the hop's serialisation term | `data rate` of the `PPP_DS3` link, OVERRIDDEN as a plain double | 1 Mbit/s makes the transmission time of one frame (4.216 ms) four times the propagation delay, so the two terms of a hop cannot be confused: dropping either would be a 19 % or an 81 % error, not a rounding difference. Overridden rather than left at the DS3 symbol so the number is the case's own. |
| `prop_delay_s` | 1e-3 | the stream delay | `delay` of the link, an explicit NUMBER of seconds | 1 ms per hop, non-zero on purpose so the delay statistic shows whether propagation is in it at all. Explicit so the link model cannot fall back to its distance-based default, which at this geometry would be a third of a microsecond - a difference the comparison would then have had to explain. |
| `payload_bytes` | 500 | `Packet Size` of our generator | `Packet Size` of `ip_traf_gen`, in **BYTES** | 4000 bits of payload, 4160 with the IPv4 header, 4216 on the wire. Well under the MTU, so nothing is fragmented. A whole number of bytes because their generator computes `8 * (int) outcome` and would truncate. |
| `interval_s` | 0.02 | `Packet Inter-Arrival Time`, `constant (0.02)` | the same attribute, `constant (0.02)` | 50 packets/s: 21.1 % of a link and 0.05 % of a forwarding CPU. Both queues stay empty, which is what makes the closed form exact. Constant on both sides, set explicitly - the generator's own default is a distribution. |
| `forwarding_rate_pps` | 1e5 | `processing.forwarding_rate` of each router | `IP Processing Information`.`Datagram Forwarding Rate` = 100000, `Forwarding Rate Units` = packets/second, `Processing Scheme` = Central Processing | 10 us per router. **Set explicitly on both sides** - see "the forwarding-rate default" below, which is where the first capture disagreed. |
| `start_s` | 1.0 | `Start Time` | `Start Time` of the flow row | the first datagram leaves after the model has settled. The routes are static, so there is nothing to converge. |
| `mtu_bytes` | 1500 | `mtu` of every interface | the interface default | only a guard: the runner refuses the case if payload + header would exceed it, because then the per-hop delay, the hop count and the packet rate would all mean something else. |
| `tos` | 0 | `Type of Service`, SET on our generator | **not set by the generator program**: the host node model's own declared default for that field of the flow row, which is Best Effort (0) | Best Effort on both sides, but by different routes, and the difference is worth stating because it is the "a default nobody read" class: ours is an explicit parameter, theirs is a default that was READ (2026-12-10, in an EMA readback of the installed host node model, where the field is declared with default value `Best Effort (0)`). So it cannot be called pinned on their side - it is a default whose value is known. With `QoS Information` = None everywhere the ToS reaches no decision on either side, and no compared number depends on it. |
| QoS scheme | None | `qos_scheme = None` on every interface | **not set by the generator program** either: `QoS Information` = None is the promoted default of the interface rows of both node models, READ back the same way (every interface row of the installed host and router node models declares it with the symbol None) | the one configuration in which neither simulator has an IP output queue, so the only queue a datagram can wait in is the forwarding CPU's. MEASURED in the installed `ip_dispatch`: an `ip_output_iface` child is spawned only for an interface that appears in the QoS list with a queue-management attribute. |
| routing protocols | none | `routing_protocols = 0` on every interface | `Routing Protocol(s)` = None, set by the generator on the **six router** interface rows; a host row has no such field at all (the generator passes no value for a host) | static routes only, so the scenario carries **no control traffic at all** and every datagram on every link is a datagram of the flow. A host of that model originates no routing protocol in the first place, which is why the field is absent rather than None. |
| lower layer | PPP | `IfaceConfig::lower = LowerLayer::Ppp` | `ppp_ip_station_adv` / `slip2_gtwy_adv` on PPP links | both sides' IP layer adds one 56-bit PPP header per datagram on the way out and strips it on the way in, so the two scenarios are the same KIND of link. **But on our side this declaration reaches no compared number**: this case has no transmitter module, so the serialisation of a frame is a constant stream delay the case computes itself from `kPppHeaderBits` (see "what our side's delay is made of" below). The first capture's 224 us was fixed in the closed form, not by this declaration. |
| `seeds` | 2, 9002, ..., 73002 | the same ten | the same ten | ten widely separated seeds, the same list on both sides so the replications are paired. The operating point is deterministic on both sides, so they PROVE that rather than average anything (all ten runs of each side give the same number to the last bit, and the reference executed exactly 173,425 events for every one of them). Separated rather than consecutive, which is the form the seed-stream check of `sim/docs/validation.md` section 12 settled on. |
| window | [10.005, 100.005) s | `warmup_s` / `duration_s` | `-duration 100.005`, the window applied by our own reduction of their series | offset off every write instant by a quarter of an interarrival (the generator fires at 1.0 + 0.02k), which is step 4 of "adding a case": a window edge on a write instant is where a few picoseconds of the reference converter's clock drift decide a whole sample. Both ends are offset by the same amount, so the window is exactly 4500 interarrivals long and every sum and count over it is exact. |
| `partitions` / `threads` | 4 / 4 | node *i* on partition *i* mod 4 | n/a - their kernel is sequential | the chain is a line of five nodes with a millisecond of lookahead on every link, so a *protocol* model is really cut four ways here - the determinism gate reports all seven requested configurations as effective, which no case on this branch could say before. Every number must be bit-identical to the single-threaded one. |

### Parameters that could not be made to correspond

* **The link transmitter.** Their hop is a `ptp_tx` / `ptp_rx` pair plus a link; ours is a stream
  whose delay is propagation **plus** the serialisation of one frame, because our process engine
  has no transmitter module yet. With a constant frame size the two are numerically identical
  (and the operating point keeps the link queue they replace empty), but the *mechanism* is not
  the same one, and a case with a variable frame size or a busy link could not be built this way.
  That is a limitation of this case, not a disagreement: nothing in the compared numbers can
  distinguish them here. What it costs the comparison is set out immediately below - it is the
  reason 99.86 % of our end-to-end delay is a constant this case supplies.
* **The host's forwarding CPU.** Neither side charges a processing delay at h1 or h2, but for
  different reasons: ours sets no forwarding service on a host (`forwarding_rate = -1`, Efficiency
  Mode), theirs leaves the host node model's own default, which READ BACK from the written model
  (2026-12-10) is `Datagram Forwarding Rate` = Infinity - i.e. no service by construction, against
  the 100000 the generator sets on every router. Two independent readings agree, then: that
  attribute, and the delay decomposition itself - the fixed part of their end-to-end delay is
  exactly 4 hops and **3** services, not 5. (Until the review the claim rested on the
  decomposition alone.)
* **The flow's protocol number.** Our generator registers with `ip_encap` under the protocol name
  `udp`, because our `ip_encap` maps a higher-layer protocol *name* to a fixed protocol number
  (spec 7.1) and has no equivalent of the reference generator's auto-assigned id. The number
  reaches the datagram header and nothing else: no compared statistic depends on it, nothing in
  either scenario demultiplexes on it (there is exactly one flow and one higher layer), and the
  datagram size is the same either way. It would matter in a case with two flows of different
  protocols, or with any ACL or QoS classification on protocol.
* **Their seed.** It changes nothing in this scenario (identical event counts and identical
  numbers over ten seeds), so the ten reference runs are a determinism proof on their side rather
  than ten samples of a distribution. A case whose reference quantity were random would need many
  more.

### What our side's delay is made of, and what the comparison therefore tests

This is the honest accounting of the end-to-end delay, and it limits what the case may claim.
Our runner gives every hop the stream delay `prop + (dgram_bits + kPppHeaderBits) / rate`
(`case_ip_forward_chain.cpp`, `hop_delay` from the closed form's `per_link_s`), because there is
no transmitter module to serialise anything; and with `qos_scheme = None` no `ip_output_iface`
child is spawned, so nothing in our model ever puts a datagram on a wire at a bit rate. Of the
compared 20.894 ms, **20.864 ms (4 x 5.216 ms, 99.86 %) is that constant** and 30 us (3 x 10 us,
0.14 %) is a model mechanism, the forwarding-CPU service.

MEASURED on this branch, 2026-12-10: with the case's interfaces set back to
`LowerLayer::Unspecified` - so that our IP adds no PPP header anywhere - the whole output of
`netlab-validate run-stats ip-forward-chain --seed 2` is **byte-identical**, the comparison is
still 7 pass / 0 fail and `netlab_validate_tests "[ipchain]"` still passes every assertion it had
at the time (1808; the file has one test case more since). So:

* the PPP declaration and the serialisation term of our model are **invisible to this case**. What
  moved our number when the capture disagreed was the closed form's `frame_bits`, not the
  declaration;
* on the delay, the case compares the **reference simulator against the closed form**, with our
  side contributing the hop count, the service count and the fact that nothing queues - a
  three-way agreement in the sense that three numbers agree, but not three independent parties on
  the serialisation term;
* therefore the 56-bit framing and the per-hop serialisation need their own guard, and it is
  outside this case: `sim/modules/ip/tests/test_ppp_framing.cpp` asserts the SIZE our IP puts on
  the wire out of a PPP interface and the size a router puts on the wire when it received the
  datagram on one, over the four combinations of (incoming PPP?, outgoing PPP?), so the add path
  and the strip path are isolated from each other, in both places our IP adds the header (the
  forwarding core's send site and `ip_output_iface`'s). Mutation-checked, final sources:
  disabling the core's add fails 3 of its test cases (11 assertions), disabling the strip 2 of
  them (5 assertions) and disabling the output interface's add 1 of them (1 assertion) - and in
  every one of the three runs nothing else fails: not the rest of the 113-case ip suite, not this
  case's seven comparisons, not its `[ipchain]` assertions. That is the paragraph above, measured
  from the other side.

What the delay comparison *does* test, in the terms above: that our chain delivers over exactly
four hops and three forwarding services and that no queue forms anywhere. The magnitude of a
service is tested too, but by row 5 rather than by this row; the magnitude of a hop is the one
thing the delay cannot test on our side, because it is the number the case handed the engine.

## The two mismatches the first capture found

MEASURED 2026-12-10 on the reference scenario (15 s exploratory run, seed 2, probe route,
`-vector_header` at 17 digits), against the case's closed form as it then stood:

| statistic | reference | the case said |
|---|---|---|
| `chain.h2.traf_gen.IP Traffic Generator.Delay (secs)` | 0.020924 s | 0.02067 s |
| `chain.r2.ip.IP.Processing Delay (sec)` | 2.0e-5 s | 1.0e-5 s |
| `IP.Number of Hops` | 4 | 4 |

The 254 us delay difference decomposes **exactly**, to all 17 printed digits:

    0.020924 = 4 * (1 ms + (4160 + 56) bits / 1e6 bit/s) + 3 * 2.0e-5 s

which names both causes, and both are **parameters of the two scenarios**:

1. **56 bits of PPP framing per datagram per hop**, 224 us over four hops. Their hosts and routers
   put IP on PPP point-to-point interfaces and their IP layer adds a 56-bit PPP header there. Our
   `ip` module models exactly that (`ip::kPppHeaderBits` = 56 on an interface whose lower layer is
   `Ppp`, spec 10.3 - and the `tcp-transfer` case measured the same 7 bytes of framing
   independently), but this case's interfaces were left at `LowerLayer::Unspecified`, so our links
   were not the same kind of link as theirs. Two separate things were therefore changed, and only
   one of them moved a number: the closed form's `frame_bits` gained the 56 bits (this is what
   fixed the 224 us, on our side and in the analytic reference alike), and the interfaces were
   declared PPP so that the two scenarios describe the same kind of link. The declaration changes
   no compared number - MEASURED, see "what our side's delay is made of" above - and the framing
   is guarded in the `ip` module's own tests instead.
2. **The forwarding-rate default.** The case asserted that 100000 packets/s was the installed
   router's own default and that the reference side therefore needed no attribute for it. That is
   the **process** model's documented default (read in `ip_dispatch`'s attribute block: default
   100,000 with symbols 5,000 / 50,000 / 100,000 / Infinity / Efficiency Mode); the **node** model
   overrides it, and a router left alone measured 2.0e-5 s per datagram, i.e. 50000 packets/s.
   Fixed by setting `IP Processing Information` explicitly on every reference router.

Neither fix touches a model. The second one was verified rather than assumed, with a diagnostic
run at a deliberately different value:

| explicit `Datagram Forwarding Rate` | `IP.Processing Delay (sec)` | end-to-end delay |
|---|---|---|
| 10000 | 1.0e-4 s | 0.021164 s |
| 100000 | 1.0e-5 s | 0.020894 s |

That pair establishes three things at once: the attribute takes effect (so it is not being
silently discarded, which is the documented trap of a promoted attribute whose declaration does
not match), the forwarding CPU charges **one** service per forwarded datagram and not two, and the
part of their delay that does not depend on the forwarding rate is 0.020864 s = 4 * (1 ms +
4216/1e6 s) - which is **their** 56-bit framing, measured rather than argued. It is a measurement
of the reference simulator; our own framing is not in it, for the reason the section above gives.

## The seven numbers, and the verdict

Window [10.005, 100.005) s = 4500 interarrivals, ten paired seeds, the probe route
(`-probe NLIP-chain3`), `capture mode "normal"` on every probe so a probe-collected vector is the
raw sample series and reduces with exactly our own arithmetic.

| statistic | reduction | closed form | reference | ours | difference | band | verdict |
|---|---|---|---|---|---|---|---|
| `h2.traf_gen` `IP Traffic Generator.Delay (secs)` | mean | 0.020894 s | 0.020894000000010179 | 0.020893999999998712 | -1.1467e-14 s (-5.5e-13 rel.) | 3e-14 s | pass |
| `h2.traf_gen` `...Traffic Received (packets/sec)` | sum/time | 50 | 50 | 50 | 0, bit-identical | 1e-9 | pass |
| `h2.traf_gen` `...Traffic Received (bits/sec)` | sum/time | 200000 | 200000 | 200000 | 0, bit-identical | 2e-7 | pass |
| `(global)` `IP.Number of Hops` | mean | 4 | 4 | 4 | 0, bit-identical | 1e-12 | pass |
| `r2.ip` `IP.Processing Delay (sec)` | mean | 1e-5 s | 1.000000000230162e-05 | 1.000000000000069e-05 | -2.3009e-15 s | 3e-14 s | pass |
| `r2.ip` `IP.Traffic Received (packets/sec)` | sum/time | 50 | 50 | 50 | 0, bit-identical | 1e-9 | pass |
| `r2.ip` `IP.Traffic Sent (packets/sec)` | sum/time | 50 | 50 | 50 | 0, bit-identical | 1e-9 | pass |

All seven agree, the closed form included, so the three columns hold the same numbers to within
the bands - but the three columns are not three independent parties on every row, and seven rows
are not seven quantities: the two subsections below say what each row is worth. Both sides are
deterministic (ten runs, zero variance each), so the
verdict takes the exact branch of the decision rule (`|d| <= Delta`) and no t-test is involved -
which is the strongest statement this harness can make about a difference, and it is available
only because the operating point is below congestion by construction.

### How many independent quantities are really compared: four, not seven

The seven rows are seven statistics of the two simulators, but they are not seven independent
quantities, and the case must not be read as seven checks:

1. **the end-to-end delay** (row 1). On our side 99.86 % of it is the per-hop constant the case
   itself supplies; what it tests is that the datagram crosses exactly four hops and three
   forwarding services and that nothing queues (section "what our side's delay is made of"). On
   the reference side the same number *does* measure their serialisation and their framing, so the
   row is a check of **the closed form against the reference simulator**, with our side agreeing
   on the counts.
2. **the hop count** (row 4) - the TTL decrement, one per transit router. The one row that is a
   model result on both sides and shares no mechanism with any other row: it is also the only
   integer, and the only quantity of the seven that no arithmetic on the parameters could have
   produced from another row.
3. **the per-hop forwarding delay** (row 5) - one CPU service of `1/forwarding_rate` at the middle
   router. This is also the 30 us that row 1 contains three times, so rows 1 and 5 share a
   mechanism.
4. **the flow's packet rate**, 50/s, reported at three places: into r2 (row 6), out of r2 (row 7)
   and at the sink (row 2). Three statistics of one quantity; what the three together add is
   *where* nothing is lost or duplicated, not three numbers. Row 3, the sink's throughput in bits,
   is **not independent of row 2 at all**: every payload is the same constant 500 bytes, so it is
   row 2 times 4000 bits exactly, on both sides. It is kept because it is the one bits-per-second
   statistic both sides register (IP's own statistic set has none for unicast), i.e. it checks the
   *spelling and shape* of a bit-rate statistic rather than a new quantity.

So: seven statistics compared, four quantities, of which one (the delay) is mostly a parameter on
our side and one (the throughput) is the arithmetic image of another.

Five of the seven are **bit-identical** across the two simulators, and the two that are not are
the two time quantities, whose differences (1.1e-14 s and 2.3e-15 s) are below one `ulp` of the
run length. Being bit-identical is a statement about the reductions, the sample instants and the
exactness of the window - the rates are sums of 4500 impulses over a whole number of interarrivals
on both sides - and not five independent agreements.

### The bands, argued before the capture

The band of every statistic was declared in the case before any reference number existed, and
nothing about it was changed afterwards:

* the two **time** quantities: 3e-14 s absolute, no relative term. Each side forms a time sample as
  the difference of two absolute simulation times held as doubles, so a sample carries up to
  `ulp(t)`, a window mean of such samples the same, and the difference of the two sides' means at
  most `2 * ulp(duration_s)` = 2.84e-14 s for a 100.005 s run - rounded up to 3e-14. This is the
  bound the coax capture measured the shape of (`sim/docs/validation.md` section 6, "Where the
  6.9e-16 s comes from"), and `tests/test_case_ip_forward_chain.cpp` pins the declared band to it
  from both sides (at least the bound, and under ten times it) so that neither a longer run nor a
  widened band can slip through.
  The measured differences use 38 % and 8 % of it.
* the four **rate** quantities: 1e-9 absolute with a 1e-12 relative term. They are sums of 4500
  impulses over a window that is a whole number of interarrivals, so they are exact in binary on
  both sides; the band is numerical noise only, and both came out exactly zero.
* the **hop count**: 1e-12, which accepts nothing but the integer 4.

The per-sample noise was then looked at on the series rather than assumed, because that is what
sized the band. Seed 2's 4950 captured delay samples take **8 distinct values**, spanning
0.020893999999994861 to 0.020894000000026839 - an envelope of -5.1e-15 to +2.7e-14 around the
exact 0.020894, i.e. up to 1.9 `ulp(t)` for a sample, which is the difference of two absolute
times each rounded onto the double grid. Their window mean lands 1.0e-14 above exact, ours
1.3e-15 below, and the band is on the mean. The same shape appears in their processing delay
(9.9999999996199998e-06 to 1.000000000317e-05, ±0.5 `ulp(t)` at t ~ 50 s). This is the quantisation
the coax capture characterised binade by binade; nothing here is new behaviour, and the bound
`2 * ulp(duration_s)` covers it as derived.

What the time band still refuses, on this scenario: one bit of datagram size is 1e-6 s, one missing
forwarding-CPU service 1e-5 s, the PPP header 5.6e-5 s per hop, one missing hop 5.216e-3 s - eight
to eleven orders of magnitude above it. Our own time grid is 1 ps, 33 times the band, so the
smallest difference that could be a *modelling* difference at all is already outside it.

### Determinism

    ip-forward-chain: identical numbers over 7 effective configurations (1p/1t, 1p/2t, 2p/1t,
    2p/2t, 2p/4t, 4p/4t, 4p/8t)

(verbatim output of `netlab-validate determinism ip-forward-chain`, 2026-12-10.) All seven
requested configurations are **effective** here - unlike the coax case, where a shared medium
forces one partition and three of the seven repeat another - because the chain is a line of five
nodes with a millisecond of lookahead on every link. So a protocol model is genuinely cut four
ways here - no case on this branch could report that before - and every per-seed number is still
bit-identical.

### What agrees beyond the reduced numbers

The coax capture's lesson was that a statistic's *shape* has to be compared on the series and not
on a reduction (issue E-V5 in `sim/docs/ethernet.md`: their `Ethcoax.Load` is a held level, ours an
impulse - invisible to every reduction that case used). Checked here, and this time it agrees:

* **the sample instants coincide to the picosecond.** Their first delivery is at t = 1.020894 s and
  their r2 processing-delay series spans [1.010452, 99.990452] s; ours spans the same two instants
  (`netlab-validate run-stats ip-forward-chain --seed 2` against
  `netlab-validate inspect-export` on the staging file).
* **both sides write a rate statistic as a sample followed by a zero at the same instant.** Their
  generator's `IP Traffic Generator.Traffic Received (bits/sec)` series carries 9900 samples for
  4950 datagrams, with min 0 and max 4000, and the router's two `IP.Traffic ... (packets/sec)`
  series carry 9900 each with min 0 and max 1; each ends at the same instant as the
  one-per-datagram delay series beside it - so the zero is at its sample's own instant and not at
  the next one. Ours carry 9900 over the same spans.
  A `time-average` of these statistics would therefore agree too, where on the coax case it is
  100 % wrong.
* **the counts agree exactly**: 4950 delay samples, 4950 hop-count samples and 4950 processing
  delays per router on each side, which is 99 s of 50 packets/s.

### What is not compared, and why

* **`IP.Processing Delay (sec)` at the hosts.** Our h1 registers the statistic and writes 4951
  samples of zero; the reference's hosts were not probed for it. It is not in the case because
  "zero against unmeasured" is not a comparison. That neither side charges a host service is
  carried by the delay decomposition and by their host model's own `Datagram Forwarding Rate` =
  Infinity instead; what a probe would still settle is only whether their host writes the
  statistic at all (issue I-V1 in `sim/docs/ip.md`).
* **The per-hop throughput in BITS.** It cannot be compared, and not because of our side:
  MEASURED in the installed `ip_dispatch`, the reference's IP module registers no unicast
  bits-per-second statistic at all - its local set is `Traffic Sent`/`Received`/`Dropped
  (packets/sec)` and their multicast and broadcast variants, and the only `bits/sec` name in it is
  `Multicast Traffic Dropped (bits/sec)`. So the per-hop comparison is in packets, and the bit rate
  is compared where both sides do register it: at the sink's generator.
* **`IP.Traffic Dropped (packets/sec)` at any hop.** Both sides register it and neither writes it
  here, because nothing is dropped - and a statistic that was never written must be refused rather
  than read as 0 (`sim/docs/validation.md` section 12). So "nothing is dropped" is carried by the
  in/out pair at the middle router and by the sink's rate, not by the drop counter. Our side's
  silence is additionally asserted by the case's own tests.
* **A `time-average` of any statistic.** The evidence above says it would agree, but it is
  evidence about the series, not a captured comparison; adding the reduction would mean re-running
  both sides, and no number of this case depends on it.
* **The queueing delay itself.** This case is deliberately below congestion, so every queue is
  empty and the queueing term is zero on both sides. It therefore pins exactly those *fixed* costs
  of the forwarding path that our model produces - the CPU service per transit router, the hop
  count, losslessness, and the counts in which they enter the delay - and says nothing about the
  queue discipline under load. That is the next
  case, and - correcting what this file used to say - lowering `interval_s` alone does not get
  there on either resource:
  * **the forwarding CPU.** Its queue needs `interval_s` near `1/forwarding_rate` = 10 us, but at
    this link rate the runner's own load guard refuses the case first: it requires
    `frame_bits / interval < rate/2`, i.e. `interval_s > 8.432 ms` at 4216 bits and 1 Mbit/s (at
    `interval_s` = 2e-5 s the framed load would be 210.8 times the link rate). So the link rate
    has to be raised - above 422 Mbit/s for `interval_s` = 2e-5 s - or the payload cut, at the
    same time as the interarrival, and the reference link's `data rate` with it.
  * **the link, or the IP output queue.** This is the one our side cannot model at all today: with
    the serialisation folded into a constant stream delay, any number of datagrams can be in
    flight on one hop at once, so there is no link queue to load (see "the link transmitter"
    above). Reaching it needs a transmitter module or a per-hop output queue on our side - new
    tooling, not a parameter.
* **Fragmentation, the TTL expiry drop, ICMP, multipath, QoS.** None is reached at this operating
  point. The hop count proves the decrement happens, not what happens when it reaches zero.

## The reference side, and how it is rebuilt

    op_mkema -m NLIPchain
    NLIPchain.dev32.i0.em.x NLIP-chain3 3 1000000 0.001 0.02 500 1.0 100000

(arguments: base name, routers, link rate bit/s, propagation delay s, interarrival s, payload
**BYTES**, start s, forwarding rate packets/s. The payload is in bytes here because the
generator's own attribute is: MEASURED in `ip_traf_gen`, which computes `8 * (int) outcome`.) Both
files are written under the one base name, so `-probe NLIP-chain3` finds the probe list. Everything
the program and the capture create in the VM starts with **NLIP**, because the model directory is
shared with other agents, and every result container is deleted again at the end of its seed.

The capture is `src/nlipchain_capture.sh <repo>/sim <staging dir> [first] [count]` beside the
program: one batch file per group of seeds instead of one VM round trip per conversion (ten seeds
cost two VM jobs instead of eighty), with the same provenance block the repository's own
`fetch_reference.sh` writes, from the repository's own `lib.sh`. One `op_cvov -vector_data`
invocation per pattern, because the converter takes exactly one pattern per invocation.

Re-deriving the numbers needs no VM:

    netlab-validate parse-export --case ip-forward-chain \
      --out sim/validation/reference/ip-forward-chain/opnet.ref <the ten staging files>

reproduces the checked-in file, so a parser fix is re-applied to this capture for free. VERIFIED
on 2026-12-10 from the ten staging files: every one of the 7 statistics x 10 runs comes out
identical, and the only two lines that differ are provenance: `meta exported` and `meta command`
are both carried over from ONE of the ten staging files (the checked-in file took seed 17002's,
a re-derivation that lists seed 2 first takes seed 2's), so they depend on the order the files are
passed in and not on when the re-derivation ran. The staging
files themselves live outside the repository
(`~/netlab-oracles/opnet/ema/refroot/ip-forward-chain/staging/`): they are the reference
simulator's own converter output.

### The statistic names, as a real export spells them

| statistic | hierarchical name in the export |
|---|---|
| the hop count (global) | `IP.Number of Hops` |
| the end-to-end delay | `chain.h2.traf_gen.IP Traffic Generator.Delay (secs)` |
| the sink's rates | `chain.h2.traf_gen.IP Traffic Generator.Traffic Received (bits/sec)` / `(packets/sec)` |
| the middle router's | `chain.r2.ip.IP.Processing Delay (sec)`, `chain.r2.ip.IP.Traffic Received (packets/sec)`, `...Traffic Sent (packets/sec)` |

So the local names carry their module component (`.traf_gen.`, `.ip.`), which is what a probe that
names a module produces, and the annotation column reads `<module> of <subnet>.<node>`. Note the
two spellings that are easy to get wrong and that a real export settles: the generator's delay is
**`Delay (secs)`** while IP's own processing delay is **`Delay (sec)`** - and
`tests/test_cases.cpp` now pins the whole `IP Traffic Generator.*` group to the five names the
installed model registers, so a near miss cannot come back.

## Why this operating point

Every term of the delay has a closed form only while no datagram ever waits, and that is what makes
a disagreement with the reference simulator a *modelling* difference rather than noise: no band has
to be argued statistically, and the case doubles as a check against theory - with the one
qualification that on the delay row our number is mostly the theory itself, so there the check is
theory against the reference simulator (see "what our side's delay is made of"). The runner
enforces the regime rather than trusting the parameter table - it refuses the case if the framed
load exceeds half the link rate, if two forwarding services do not fit into one interarrival, or if
a datagram would be fragmented - so a parameter edit cannot quietly move the case into a regime
where the closed form stops holding while the analytic reference stays behind.
