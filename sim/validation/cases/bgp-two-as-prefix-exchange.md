# Case specification: `bgp-two-as-prefix-exchange`

**This file is a specification, not case notes.** It describes a case that does not exist: there is
no `ValidationCase` for `bgp` in `sim/modules/validate/src/cases.cpp`, no runner, no `analytic.ref`
and no `opnet.ref`. What follows is what the case will be, written before any reference data
exists, so that the parameters, the compared names and the bands are on record in the order
`sim/docs/validation.md` section 8 requires.

Status: **specified, not yet measured.** `state = CaseState::Pending`.

**Clean room.** Statements below about the reference simulator are statements about statistic
names, attribute names, process-model counts and file kinds - facts - read off the read-only
installation at `/home/user/opnet_std/std/`. No source text, comment or documentation prose of that
installation appears here or anywhere under `sim/`.

---

## 1. What the case is

Four routers in two autonomous systems: `r1` and `r2` in AS 65001, `r3` and `r4` in AS 65002. One
eBGP session, `r1`-`r3`, over a point-to-point link. One iBGP session inside each AS, `r1`-`r2` and
`r3`-`r4`, with next-hop-self set on the eBGP speaker of each AS. Each AS originates ten /24
prefixes out of its own /16. Nothing fails, nothing is withdrawn, no policy filters anything out;
the question the case asks is whether the two implementations reach the same Loc-RIB by exchanging
the same number of messages of the same size.

It is the smallest topology that exercises what BGP is: an eBGP session that changes the AS path, an
iBGP session that does not, the next-hop rewrite that makes an iBGP-learned route usable, and the
iBGP split-horizon rule that stops `r2` from re-advertising to `r1`. A two-router single-session
case would exercise the first of those and none of the other three. This is scenario (a) and
scenario (c) of `sim/docs/spec-bgp.md` section 20.12 merged into one topology, for the reason
section 8 of this file gives: a case is one scenario at one operating point, and merging two of the
spec's four is as far as that stretches honestly.

## 2. The structural gap, stated before the parameters

**BGP cannot ride this project's real `ip` module today.** The `tcp` module hands a datagram down
with an `inet_encap_req` ICI whose `dest_addr` is a *string*; `ip_encap` reads that field as an
integer. Every network test of the `bgp` module therefore runs against a relay stub
(`bgp_test_relay` in `sim/modules/bgp/tests/bgpnet.hpp`, with `BgpSetup::use_route_api = false`) in
place of `ip`.

That is not a detail a case can route around. A validation case compares *this* simulator against
the reference, and the reference's BGP runs over its own `ip_dispatch` with its own TCP underneath.
A case built on the relay stub would be comparing our stub against their stack, and whatever it
reported would not be a parity claim worth making - the same judgement `sim/docs/mpls.md` reaches
about its own forwarding gap, and the same one `sim/docs/validation.md` section 11 makes about
`ip-forward-chain`'s missing transmitter.

So the first line of `blocked_by` is the ICI mismatch, and this case is **not** written until it is
fixed. The other three blockers are mechanical: `netlab_validate` does not link `netlab_bgp`; the
module has no non-test topology builder, only the header-only `BgpNet` inside its test target; and
BGP's configuration has no attribute path at all - `declare_attributes()` publishes the names and
nothing parses a node's tree back into a `BgpConfig`, so the only way in is the process-global
`set_bgp_setup(ObjId, BgpSetup)`. The last of those also means **`BGP Sim Efficiency Mode` cannot be
set as a simulation attribute on our side**; it is a field of `BgpSetup`, and the case's description
has to say that the two sides reach the same configuration through different doors.

## 3. The topology and configuration, parameter by parameter

| parameter | our side | reference side | why they correspond |
|---|---|---|---|
| routers | 4: `r1`, `r2` (AS 65001), `r3`, `r4` (AS 65002) | 4 `slip8_gtwy_adv` nodes | verified to instantiate a `bgp` module; the install ships no non-`_adv` variant. The RIP and OSPF cases use the same family |
| links | 3 duplex point-to-point: `r1`-`r2`, `r1`-`r3`, `r3`-`r4` | 3 `PPP_DS3` duplex links | one link per session, so a message count is also a per-link count and a defect in session multiplexing cannot hide |
| link rate | 44736000 | `data rate` 44736000 | explicit on both. It affects no compared number here - the window is 300 s and BGP's whole exchange is a few kilobits - and is pinned so neither side runs an unstated default |
| link delay | 0 | `delay` 0, set **numerically** | not `Distance Based`, which would turn the nodes' grid positions into the propagation delay |
| addressing | `10.1.(k).0/30` on link *k*; AS 65001 originates `172.16.0.0/24` .. `172.16.9.0/24`, AS 65002 `172.17.0.0/24` .. `172.17.9.0/24` | the same, set explicitly | the originated prefixes are **not** interface addresses, so the route count is a property of the configuration and not of the topology, and the two sides cannot disagree about which link got which /30 (the trap `rip-convergence` paid for: the reference numbers its links from zero in creation order) |
| prefixes per AS | 10 | 10 | ten is enough that an UPDATE carries several NLRI and the per-message accounting is tested, and small enough to stay under any aggregation threshold. It is also `spec-bgp.md` 20.12 scenario (a)'s number |
| sessions | `r1`-`r3` eBGP, `r1`-`r2` and `r3`-`r4` iBGP | the same, through `BGP Parameters` | |
| next-hop-self | on, at `r1` and `r3` | on | without it the iBGP peer learns a next hop on a subnet it has no route to, and the route is unusable on both sides - a correct behaviour that would make the Loc-RIB comparison about reachability rather than about BGP |
| keepalive / hold | 60 s / 180 s | the shipped defaults, set explicitly on our side | the reference's own defaults are what the case compares against; ours are written down where they can be read and disagreed with, which is `rip-convergence`'s discipline |
| `Start Time` | `constant (70)` | the same (the shipped default) | left deterministic on purpose. BGP's two random draws are both jitters (section 7); with `Start Time` constant, the only spread in the case comes from them |
| `BGP Sim Efficiency Mode` | `BgpSetup::config.sim.sim_efficiency_enabled = false` | `-"BGP Sim Efficiency Mode" 0` | enabled - its default - the KeepAlive and Hold timers are suppressed (`spec-bgp.md` section 5.3), and a 300 s window would see no KeepAlive at all. The direct analogue of `rip-convergence`'s `RIP Sim Efficiency` 0 |
| `IP Routing Table Export/Import` | n/a | `-"IP Routing Table Export/Import" 1` | a capture preference. It is what makes every `ip` module write its forwarding table into the run's OT report, which is where this case's route counts come from (section 4) |
| `IP Dynamic Routing Protocol` | n/a | `BGP` | the interface default is RIP. The symbol is attested in the install's `ip_dispatch` process model |
| the four log limits | set to the reference's defaults | the four `BGP * Log Message Limit` attributes, attested in the install's BGP notification-log support header | log volume is not compared, but a run that hits a limit behaves differently, so the limits are pinned |
| window | `warmup_s` 150.005, `duration_s` 300.005 | `-duration 300.005` | the post-convergence steady state. BGP converges here within seconds of `Start Time` = 70 s; 150 s of warm-up discards the whole exchange and the window then sees KeepAlives only, which is a closed form in the keepalive interval. 150 s is 2.5 keepalive intervals, deliberately **not** a whole number of them - see the band argument in section 5 |
| `partitions` / `threads` | 2 / 2 | n/a | so the gate exercises the parallel engine. Four nodes on three links partition into two groups |
| seeds | 20, sampled, declared when the case is written | the same 20 | **not** an arithmetic ladder. The reference's first draw is affine in the seed, and here that first draw is a KeepAlive jitter on every speaker, so an evenly spaced list makes each speaker's first interval a rank-1 lattice (`sim/docs/validation.md` 12.1) |

### The five deviation flags, and which this operating point puts out of reach

`sim/docs/spec-bgp.md` sections 18.2-18.6 record five switchable deviations. Two of them default to
*our* behaviour rather than the reference's and both change the size of an UPDATE:

| id | flag | default | this case |
|---|---|---|---|
| 18.2 row 17 | `med_size_guarded_by_local_pref` | off (ours) | **out of reach**: no LOCAL_PREF is set anywhere in this scenario, so the reference's 56 extra bits cannot be charged |
| 18.2 row 18 | `ext_comm_size_uses_std_count` | off (ours) | **out of reach**: no communities, standard or extended, are attached |
| 18.4 row 37 | `igp_metric_skips_bgp_recursion` | off | out of reach: decision step 8 is never decisive here, because no two paths to one prefix survive to it |
| 18.5 row 43 | `as_path_match_head_segment_only` | on (reference) | matches, and unreachable anyway: no positional AS-path condition is configured |
| 18.5 row 46 | `allow_as_in_disables_all_checks` | on (reference) | matches; `allow-as-in` is not configured |

Choosing an operating point at which the two size-affecting deviations cannot fire is deliberate,
and it is what makes section 5's bits/sec band defensible at all. It is also, honestly, a
*restriction* on what the case proves: `spec-bgp.md` 21.4 item 22 asks for one captured UPDATE size
per scenario to settle whether those two defects take effect, and this case cannot settle it. A
second case with a LOCAL_PREF and a community attached is the one that can, and this specification
names it as the next thing to write rather than pretending to cover it.

## 4. The statistics compared, by registered name and dimension

Our thirteen BGP registrations and all eight of their display strings are attested verbatim in the
installation's `bgp` process model and its C body, and in **no other file of the install**. An
exhaustive scan for `BGP.`-prefixed string literals under its `bgp/` tree returns exactly our nine
distinct names and no tenth, which matches the thirteen registration calls that model makes. So no
name in this case is a guess.

Two properties of our side's series keys decide how a target is written, and both are easy to get
wrong:

* **`op_stat_rename` sets a display name only.** The series key keeps the *registered* name
  (`process::Network::write_results`, and `op_stat_rename` in the `process` KP layer). So the
  UPDATE counter is `BGP.Traffic Sent (packets/sec) [1]`, **not** `Updates Sent (packets/sec)`,
  whatever a report prints.
* **Every traffic write is a 1-then-0 pulse** at the same simulated instant (`spec-bgp.md` 16.5),
  which doubles the sample count. A `count-per-time` reduction over such a series counts twice;
  `sum-per-time` does not, and is the reduction every rate target below uses for that reason. This
  is the single most likely way for a first capture of this case to come back wrong, and it is
  written here so that it is checked rather than discovered.

### Compared

| # | our key | reference pattern | dimension | exact? |
|---|---|---|---|---|
| 1 | `r1.bgp \| BGP.Traffic Sent (packets/sec) [1] \| sum-per-time` | `...r1.bgp.BGP.Traffic Sent (packets/sec)` | packets/s | no - jittered |
| 2 | `r3.bgp \| BGP.Traffic Received (packets/sec) [1] \| sum-per-time` | `...r3.bgp.BGP.Traffic Received (packets/sec)` | packets/s | no |
| 3 | `r1.bgp \| BGP.Traffic Sent (packets/sec) [3] \| sum-per-time` | `...r1.bgp.BGP.Traffic Sent (packets/sec)` | packets/s | no |
| 4 | `r3.bgp \| BGP.Traffic Received (packets/sec) [3] \| sum-per-time` | `...r3.bgp.BGP.Traffic Received (packets/sec)` | packets/s | no |
| 5 | `r1.bgp \| BGP.Traffic Sent (packets/sec) [0] \| sum-per-time` | `...r1.bgp.BGP.Traffic Sent (packets/sec)` | packets/s | no |
| 6 | `r1.bgp \| BGP.Traffic Sent (bits/sec) \| sum-per-time` | `...r1.bgp.BGP.Traffic Sent (bits/sec)` | bits/s | no |
| 7 | `(global) \| BGP.Traffic Sent (bits/sec) \| sum-per-time` | `BGP.Traffic Sent (bits/sec)` | bits/s | no |
| 8 | `r1.bgp \| BGP.Policy Discards \| sum` | `...r1.bgp.BGP.Policy Discards` | discards | yes - exactly 0 |
| 9-12 | the **BGP route count** in each router's forwarding table at the end of the run, from the OT routing-table channel, counting the rows whose `SrcProto` is BGP | `op_res_to_xml -res <net>-DES-<n>.ot` | routes | yes |
| 13-52 | the **prefix set and next hop** of every BGP row of every router's final table | the same channel | - | yes |

The index is the message-type dimension, and the four indices are the same four on both sides:
0 totals every type, 1 is UPDATE, 2 is NOTIFICATION, 3 is KEEPALIVE. OPEN has no index of its own
and is counted in index 0 only - which is why #5 is in the list: `[0]` at `r1` minus `[1]` minus
`[3]` is the OPEN and NOTIFICATION traffic, and over this window it has to be zero on both sides.
#2 and #4 are `r3`'s received counters against `r1`'s sent counters across the same session, which
is the losslessness statement no single-ended counter can make.

#6 and #7 add the message **size** to the message count. They are the pair that separates "our
KEEPALIVE count is wrong" from "our KEEPALIVE is the wrong length", and #7 is additionally an
accounting check: the global sum must equal the four local send rates added up, which no local
statistic asserts.

#8 is in the list precisely because it must be zero. Nothing in this scenario is filtered, so a
non-zero policy-discard count on either side means a route was dropped that should not have been,
and the Loc-RIB comparison would then be comparing two different route sets while looking
plausible. A statistic whose expected value is zero is cheap and catches a whole class of silent
failure; it is also the one statistic here with no band problem at all.

**#9-#52 are the heart of the case, and they are not statistics.** There is **no route-count
statistic on either side** - `spec-bgp.md` 16.4 records that the reference's own route-count handle
is declared and never registered, so OPNET 14.5 publishes no BGP route count, and ours publishes
none either. The Loc-RIB has to be read somewhere else, and the place is the OT routing-table
channel (`sim/docs/validation.md` section 16), whose rows carry `DestAddr`, `RouteMetric`,
`NextHopAddr`, `NextHopNode`, `OutgoingIfc`, `SrcProto`, `AdminDist` and `InsertTime`. That channel
is what makes a BGP case worth building without a convergence statistic: the strongest single thing
a routing comparison can say is "both simulators reached the same table", and it is reachable here.

The expected tables, which the case's `analytic.ref` carries as closed forms:

| router | BGP rows | next hop |
|---|---|---|
| `r1` | 10 (AS 65002's prefixes) | `r3`'s eBGP interface address |
| `r2` | 10 | `r1`'s iBGP interface address (next-hop-self at `r1`) |
| `r3` | 10 (AS 65001's prefixes) | `r1`'s eBGP interface address |
| `r4` | 10 | `r3`'s iBGP interface address |

Forty rows, each contributing a prefix and a next hop. That `r2` has ten rather than twenty is the
iBGP split-horizon assertion; that `r2`'s next hop is `r1` and not `r3` is the next-hop-self
assertion; that `r1` has ten and not twenty is the assertion that it does not install its own
originations as BGP routes.

### Declared and not compared

| name | why not |
|---|---|
| `BGP.Router Convergence Duration`, `BGP.Router Convergence Activity`, `BGP.Network Convergence Duration (sec)`, `BGP.Network Convergence Activity` | all four names are attested in the install and all four are declared in `sim/modules/bgp/include/netlab/bgp/stats.hpp` - and **none of them is registered or written on our side**. The series come from the reference's shared routing-convergence package, which `spec-bgp.md` 21.1 item 5 never read and which has no equivalent here; `SpeakerRuntime::convergence_events` counts the triggers and publishes nothing. A reduction over a series with no samples is an **error** on our side and must stay one, so a target here would be an error against a real number. **A BGP convergence-duration comparison is impossible today**, and `spec-bgp.md` 20.12 names it as one of its four compared quantities, so that part of test 75 cannot be carried out |
| the reference's node-level promotions `bgp.Updates Sent` and `bgp.Updates Received` | these are *node* statistics in group `BGP`, mode `bucket/default total/sum`, with no `(packets/sec)` suffix and **no counterpart on our side at all**. They are a different registration from the module's, and the module-level `[1]` indices above are the same quantity reached the way every other case reaches one |
| the reference's protocol-independent convergence series - `Route Table.Forwarding Table Convergence Activity` / `Duration`, `IP.Network Convergence Activity` / `Duration (sec)` | our `ip` module registers no convergence statistic of any kind |
| the Loc-RIB *as the module holds it* | our RIB is reachable from `SpeakerRuntime` and the reference's is not reachable at all from a batch run. Comparing the FIB through the OT channel is the comparable form of the same question, and the difference between the two - a route the Loc-RIB holds and the FIB does not - is itself untested here |

## 5. The bands, and where each number comes from

* **#1-#5, the message-rate comparisons**: `EquivalenceBand{.relative = 0.01}`, one per cent. The
  derivation is the keepalive arithmetic, not taste. Over a 150 s window at a keepalive interval
  jittered uniformly into (45, 60] s the expected count is `150 / 52.5` = 2.857 messages, and the
  spread of that count comes entirely from where the window edges fall relative to the jittered
  cadence. One whole message in 150 s is 35 % of the mean, so a band has to be *much* wider than
  numerical noise and *much* narrower than one message; one per cent is 1/35 of a message, which
  means the comparison is really asking whether the two sides sent the **same number** of
  messages, and the relative form is there only so that the band scales if the window changes.
  **This band is decidable only if the two sides' counts are equal on every seed**, which is what
  the case is asserting; a one-message difference on one seed in twenty moves the mean by 1.75 %
  and fails. That is the intended sensitivity.
* **#6-#7, the bit rates**: the same 1 % relative, for the same reason, with the same condition
  attached that section 3 puts on the deviation flags: if #6 fails while #1 and #5 pass, the
  message size is wrong, not the count. A band cannot make that distinction; the pair of
  comparisons can, which is why both are present.
* **#8, the policy discards**: `EquivalenceBand{.absolute = 0.5}`. The expected value is 0 and the
  quantity is a count, so half a discard separates "none" from "one" with nothing in between. A
  purely relative band would collapse to nothing against a reference of zero, which the harness
  reports as inconclusive with the advice to add an absolute floor - this is that floor, declared
  up front.
* **#9-#12, the route counts**: `EquivalenceBand{.absolute = 0.5}`, for the same reason.
* **#13-#52, the prefixes and next hops**: `EquivalenceBand{.absolute = 1e-9}`, which is
  `rip-convergence`'s band for a table row read through two converters. These are integers on both
  sides and must agree exactly; the band is conversion noise and nothing else.

Note what is **not** in the list: no delay, no time. This case compares no quantity formed as a
difference of two absolute simulation times, so the `2 * ulp(duration)` derivation that sets the
bands of `ptp-link-throughput-delay` and `ip-forward-chain` has nothing to size here. That is worth
saying rather than leaving as an absence: the case's weakness is that **it compares no timing at
all**, because the one timing quantity BGP publishes is the convergence duration and that is
unreachable.

### How many seeds, and what twenty can decide

Everything except #1-#7 is exact, and three seeds would prove it. Twenty is sized for the message
rates: if the two sides' per-seed counts are equal, the per-seed numbers are identical and the
standard error of the difference is zero, so the equivalence test resolves at any n >= 2. If they
are *not* equal the sample spread is on the order of one message in 150 s - 0.0067 packets/s
against a mean of 0.019 - and twenty runs resolve a difference of means down to about
`t(0.95, 38) * sqrt(2) * 0.0067 / sqrt(20)` = 0.0036 packets/s - with the **one-sided** t of the
equivalence test, 1.686 - which is about a fifth of the mean and
well inside the 1 % band. In other words: twenty seeds cannot *rescue* a disagreement, and are not
meant to. They are there so that a disagreement is reported as a disagreement rather than as noise.

## 6. What makes this case inconclusive rather than failing

* **Fewer than two replications on either side**, which is reachable because a captured reference
  is one run per seed.
* **A bits/sec disagreement with the packet counts agreeing**, before `spec-bgp.md` 21.4 item 22
  has been settled by a measured UPDATE size. The numbers then say the messages differ in length,
  which is a known open question about two deviation flags, and a case must not convert an open
  question into a verdict. Note that this case's operating point was chosen so the two
  size-affecting flags cannot fire, so such a reading would mean something *else* is wrong with the
  size - which is informative and still not a parity verdict.
* **Any non-zero `BGP.Policy Discards` on either side.** Nothing in this scenario is filtered, so a
  discard means the two sides' Loc-RIBs are being built from different inputs and nothing
  downstream of it is a comparison. The right report is inconclusive with the count named, not a
  failure of the route-table numbers.
* **An OT report with no BGP rows**, which is the shape the `-"IP Routing Table Export/Import" 1`
  preference guards against and which has a precedent: a result-set name can make the converter
  write nothing at all, with no diagnostic and exit status 0 (section 16, measured, and it cost
  three complete captures). The capture script must check every expected export file is non-empty
  before assembling a staging file.
* **A pattern that matches nothing.** `build_reference` refuses a mapping that matches no row, so a
  five-part pattern written without the module in it is a named error and not a silent zero.

What would make it **fail**: a route count that differs, a prefix or next hop that differs, a
non-zero policy discard on one side only, or a message count outside 1 %. Those are statements about
BGP.

## 7. Randomness

Two draws on our side, both from the owning process's own stream and both affecting timing only:

* **KeepAlive jitter**, `1 - U(0, 0.25)`, i.e. a multiplier in (0.75, 1.0], so a 60 s keepalive
  fires at an interval in (45.0, 60.0]. `op_dist_uniform(x)` draws from `[0, x)`, which is what puts
  the open end at the top.
* **MRAI jitter**, `+U(0, 0.001)` s, added each time a deadline is set.

`spec-bgp.md` 20.11 test 74 asserts that the converged Loc-RIB is identical across twenty seeds,
because the jitter affects only timing. So the route tables are exact and the message rates are not,
which is exactly the split the band argument in section 5 is built on.

The reference's own randomness has not been enumerated for this case and must be before the capture:
what matters is whether its KeepAlive jitter has the same shape, because if it does not, #1-#7
compare two different cadences and the 1 % band is meaningless. That check belongs in the first
capture and is listed here so it is not skipped.

## 8. What the case does not test

* **Any withdrawal, any failure, any NOTIFICATION.** Nothing goes down, so the `[2]` index is zero
  on both sides by construction. It is not in the compared set because a statistic whose value is
  zero everywhere proves nothing about the mechanism that would make it non-zero - unlike
  `BGP.Policy Discards`, whose zero is a *control* on a mechanism this scenario does exercise.
* **Route reflection and confederations.** `spec-bgp.md` 20.12 scenarios (b) and (d) are the cases
  for those, and they are different topologies, not a parameter change.
* **Policy.** No prefix list, no AS-path condition, no community, no LOCAL_PREF, no MED. That is
  deliberate - it is what keeps the two size-affecting deviations out of reach - and it is also
  three quarters of what BGP's decision process is for. A policy case is the natural second one.
* **The tie-break.** With one path per prefix the decision process never reaches a comparison, so
  steps 2 through 13 of it are untouched. Any case that wants them needs two paths to one prefix,
  which means a third AS or a second eBGP session.
* **Aggregation, VPNv4/VRF, IPv6, graceful restart and route refresh.** Structural or absent on our
  side; the last two are absent in the reference as well.
* **Convergence timing**, for the reason in section 4.
* **BGP over anything but a point-to-point serial link**, and BGP over a real TCP session into a
  real IP stack - which is the blocker of section 2 and the reason the case is `Pending`.

## 9. The reference side: how the scenario would be built

By program, not in the GUI: an EMA generator `nlbgp.em.c` beside `nlrip.em.c` and `nlospf.em.c`
under `~/netlab-oracles/opnet/ema/`, outside this repository, writing `NLBGP4.nt.m` and
`NLBGP4.pb.m` under one base name so `-probe NLBGP4` finds the probes. The install ships **no**
`.nt.m` network model anywhere - there is not one in the whole extracted tree - so there is nothing
to adapt and the scenario has to be authored.

Three properties of the installation the generator will meet, all of which earlier cases paid for:

1. **A protocol's parameters are attributes of the module, not of the node model.** Set as
   node-model attribute assignments they are accepted without a word, stored nowhere, and the run
   then uses the process model's defaults with no diagnostic (section 18, property 3). `BGP
   Parameters` has to be declared on the module object with a properties object whose data type
   matches the process model's own definition.
2. **`-ov_file` and `-probe` are result-set names resolved against the model directory**, not
   paths.
3. **A result-set name can silently make the converter export nothing.** Check every expected file
   is non-empty.

The capture is the two-channel procedure `rip-convergence` uses: `fetch_reference.sh` per seed for
the probe channel, `op_res_to_xml` once per seed for the table channel (one snapshot only - this
case takes the final table and nothing else, so there is no need for the multiple-duration trick),
then `parse-export` and `parse-rtables --merge` into one `opnet.ref`.

Simulation attributes, which `ValidationCase::opnet_sim_attrs` carries and the staging file records:

    -"IP Dynamic Routing Protocol" BGP
    -"BGP Sim Efficiency Mode" 0
    -"IP Routing Table Export/Import" 1

One reference defect to be aware of and not to trip over: `spec-bgp.md` 18.5 row 51 records that
the results limit is read through the *configuration* limit's attribute name, and
`SimConfig::results_limit_defect` reproduces it. Setting the four log limits to their defaults
sidesteps it; setting them differently does not.

## 10. What this case would add, and what it would still leave open

Eight probe-channel statistics plus forty-four table-channel numbers. It would be the project's
third routing-protocol comparison and the first for a path-vector protocol - and it would leave
`spec-bgp.md` 20.12 test 75 **partly** done, not done: three of its four prescribed quantities
(UPDATEs per router, Loc-RIB size per router, the traffic time-average) are covered, and the
fourth, the convergence duration, is unreachable until the convergence package has an equivalent
here. That is the honest accounting, and it is the reason this specification exists in this form
rather than as a case that promises four and delivers three.
