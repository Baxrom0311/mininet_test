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
| `tos` | 0 | `Type of Service` | the same field of the flow row | Best Effort, the default on both sides. With `QoS Information` = None everywhere the ToS reaches no decision; it is pinned so it cannot drift. |
| QoS scheme | None | `qos_scheme = None` on every interface | `QoS Information` = None on every interface row | the one configuration in which neither simulator has an IP output queue, so the only queue a datagram can wait in is the forwarding CPU's. MEASURED in the installed `ip_dispatch`: an `ip_output_iface` child is spawned only for an interface that appears in the QoS list with a queue-management attribute. |
| routing protocols | none | `routing_protocols = 0` | `Routing Protocol(s)` = None on every interface row | static routes only, so the scenario carries **no control traffic at all** and every datagram on every link is a datagram of the flow. |
| lower layer | PPP | `IfaceConfig::lower = LowerLayer::Ppp` | `ppp_ip_station_adv` / `slip2_gtwy_adv` on PPP links | both sides' IP layer therefore adds one 56-bit PPP header per datagram on the way out and strips it on the way in. This is the parameter the first capture caught; see below. |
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
  distinguish them here.
* **The host's forwarding CPU.** Neither side charges a processing delay at h1 or h2, but for
  different reasons: ours has no forwarding service configured on a host, theirs leaves the host
  model's own default. The evidence that they agree is the delay decomposition itself - the fixed
  part of their end-to-end delay is exactly 4 hops and **3** services, not 5.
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
   were not the same kind of link as theirs. Fixed by declaring them PPP.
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
part of the delay that does not depend on the forwarding rate is 0.020864 s = 4 * (1 ms +
4216/1e6 s) - which is the 56-bit framing, measured rather than argued.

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

**Three-way agreement on all seven: theory, them, us.** Both sides are deterministic (ten runs,
zero variance each), so the verdict takes the exact branch of the decision rule
(`|d| <= Delta`) and no t-test is involved - which is the strongest statement this harness can
make, and it is available only because the operating point is below congestion by construction.

Five of the seven are **bit-identical** across the two simulators. The two that are not are the two
time quantities, and their differences (1.1e-14 s and 2.3e-15 s) are below one `ulp` of the run
length.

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
  "zero against unmeasured" is not a comparison. The claim that neither side charges a host
  service is carried by the delay decomposition instead.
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
  empty and the queueing term is zero on both sides. It therefore pins the forwarding path's
  *fixed* costs exactly and says nothing about the queue discipline under load - which is the next
  case and needs the operating point moved, not new tooling: `interval_s` towards
  1/forwarding_rate.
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

reproduces the checked-in file, so a parser fix is re-applied to this capture for free. The staging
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
to be argued statistically, and the case doubles as a three-way check against theory. The runner
enforces the regime rather than trusting the parameter table - it refuses the case if the framed
load exceeds half the link rate, if two forwarding services do not fit into one interarrival, or if
a datagram would be fragmented - so a parameter edit cannot quietly move the case into a regime
where the closed form stops holding while the analytic reference stays behind.
