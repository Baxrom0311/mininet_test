# Case specification: `mpls-rsvp-te-signalling`

**This file is a specification, not case notes.** No `ValidationCase` for `mpls` exists, there is no
runner and no reference file of any kind. What follows is what the case will be, written before any
reference data exists.

Status: **specified, not yet measured.** `state = CaseState::Pending`.

**Clean room.** What is said below about the reference simulator is a statement about statistic
names, attribute names, declaration counts, process-model counts, default values and file kinds -
facts - read off the read-only installation at `/home/user/opnet_std/std/`. No source text, comment
or documentation prose of that installation appears here or anywhere under `sim/`.

---

## 1. What the case is, and why it is a signalling case and not a forwarding case

Four label-switching routers in a line, `r1`-`r2`-`r3`-`r4`, with one RSVP-TE signalled LSP from
`r1` to `r4`. The case compares the **control plane**: how many Path and Resv messages each router
sent and received, how many path and reservation states it holds, and how many reservation requests
were accepted and rejected.

It compares **no data-plane number at all**, and that is not a choice about scope - it is forced.
`sim/docs/mpls.md` records that our `ip` module never fills the FEC name and never invokes
`mpls_mgr`; a search of `sim/modules/ip` for MPLS finds field and constant definitions and nothing
else. **No FTN entry can ever match on a real IP path in this product today.** Every forwarding
test of the `mpls` module runs against an `IpDriver` process that stands in for `ip_dispatch` -
builds a datagram, classifies the FEC, invokes the manager. A case built on that stand-in would be
comparing our stand-in against the reference's real `ip_dispatch`, which is not a parity claim worth
making, for the same reason `bgp-two-as-prefix-exchange.md` refuses to be built on a relay stub.

The signalling plane does not need the forwarding path. The RSVP module's statistics are counts of
messages and of states, and they are produced by `rsvp` talking to `rsvp`, which works today. So
this case is the reachable half of an MPLS comparison, and this file says plainly that it is a half.

## 2. The structural gaps, stated before the parameters

Four, in descending order of how much they bind:

1. **No `ip` -> `mpls` invocation path**, as above. It costs this case the whole data plane:
   `LSP.Traffic In/Out`, `LSP.Delay (seconds)`, `LSP.Utilization` - the six names a reader would
   expect an MPLS case to compare - are all out of reach, and so is every `Flows.*` name.
2. **`LSP.Setup Time (seconds)` is never registered on our side.** The registrar
   (`LspStatTable::ensure_setup_time`) is called from one test file and from nowhere in `src/`, so
   the two write sites in the RSVP and LSP processes are both guarded by a validity check that is
   always false. The name is attested in the install's `rsvp` process model, and `sim/docs/mpls.md`
   lists setup time among the statistics that *are* written. **That is a defect, not a documented
   limit**, and it is the single most valuable thing an MPLS signalling case would compare, because
   it is the one number that summarises the whole Path/Resv round trip. Fixing it is a prerequisite
   of this case, not part of it.
3. **`RSVP.Resv Conf Messages Received (packets/sec)` is registered and has no writer anywhere.**
   Same shape of defect, smaller consequence.
4. **The LDP transport is raw streams, not TPAL over UDP/TCP.** No transport delay, no TCP flow
   control, no connection failure. This case signals with RSVP-TE and not LDP, so the gap does not
   bite here - but it is why an LDP case is not this case.

Plus the mechanical ones: `netlab_validate` does not link `netlab_mpls`; the only topology harness
is the test-only `Scenario` in `sim/modules/mpls/tests/mplsnet.hpp`.

So `blocked_by` reads, in order: `LSP.Setup Time (seconds)` is unregistered;
`RSVP.Resv Conf Messages Received (packets/sec)` is unwritten; `netlab_validate` does not link
`netlab_mpls` and no runner is registered.

## 3. The topology and configuration, parameter by parameter

| parameter | our side | reference side | why they correspond |
|---|---|---|---|
| routers | 4 LSRs in a line: `r1` (ingress), `r2`, `r3`, `r4` (egress) | 4 `ethernet4_slip8_gtwy_adv` nodes | 214 node models in the install carry the MPLS manager and 133 carry the LDP manager; this is the one the IS-IS and OSPF cases already use, so one node model serves three reference scenarios |
| links | 3 duplex point-to-point | 3 `PPP_DS1` duplex links | a line, so the LSP has two transit hops: enough that `r2` and `r3` are genuinely mid-LSP (a Path message arrives and is forwarded, a Resv arrives and is forwarded) and the ingress/transit/egress roles are all three present |
| link rate / delay | 1544000 / 0 | `data rate` 1544000, `delay` 0 set **numerically** | not `Distance Based` |
| LSPs | 1, `r1` -> `r4`, RSVP-TE signalled, no explicit route object beyond the hop list | one LSP path object, `LSP Signaling Protocol` = 1 (RSVP) | one LSP: every message count is then also a per-LSP count and no multiplexing can hide a defect. The reference's own LSP path object is a separate model object, and section 9 says what is unknown about it |
| IGP | one, so that LDP topology discovery and the CSPF graph have a topology at all | `IP Dynamic Routing Protocol` set | required on the reference side for topology LDP and for the CSPF graph. **Which IGP is a decision the case must make and declare**, because our CSPF graph lives in `mpls` rather than in `ospf`'s registry attribute (`spec-mpls.md` 16.3) and the reference's does not |
| `MPLS Parameters.Status` | enabled per node | **must be set: the default is `Disabled`** | and so is every per-interface `MPLS Parameters.Interface Information[*].Status`. A scenario that forgets either runs with no MPLS at all and reports nothing |
| `LDP Parameters.Status` | n/a for this case | **default `Disabled`**, left disabled | this is an RSVP case; leaving LDP off keeps the LDP message counts at zero on both sides and out of the compared set |
| `LDP Discovery Start Time` | n/a | **default -1.0, meaning discovery never starts** | irrelevant with LDP off, and pinned anyway so that a later LDP case does not inherit a surprise |
| `LSP Start Time` | the LSP's own start, set explicitly | `LSP Start Time`, default 150.0 | the instant the ingress begins signalling. It has to be inside the run and before the window, and it is the anchor of the whole event sequence |
| RSVP refresh interval | set explicitly | `RSVP Protocol Parameters` | the cadence that generates every compared number in the window. See the band argument in section 5 |
| `rsvp_jitter` | **on**, which is the reference's behaviour | always on | the reference draws a refresh jitter once per node at initialisation; leaving ours off would compare a jittered cadence against a regular one |
| `CSPF Retry Timer` | n/a | default 45.0, pinned | a retry would add Path messages the closed form does not predict |
| window | `warmup_s` 200.005, `duration_s` 500.005 | `-duration 500.005` | the LSP is up well before 200 s and the window then sees refreshes only, which is the quantity section 4 compares. 300 s of window is a whole number of refresh intervals at the configured cadence, so the refresh count is exact *up to the jitter phase* - which is the whole statistical content of the case |
| `partitions` / `threads` | 2 / 2 | n/a | the gate exercises the parallel engine |
| seeds | **20, sampled** | the same 20 | and this is the case in the whole set where the sampling rule bites hardest. See section 7 |

## 4. The statistics compared, by registered name and dimension

All thirty-one of our MPLS and RSVP statistic names are attested **verbatim as single prefixed
strings** in the installation, in its `mpls` support file, its four MPLS process models and their C
bodies, and its `rsvp` process model and C body. The registration-call counts match ours exactly.
There is no thirty-second name in either tree. So, as with `atm` and `framerelay`, **the names are
not the problem here** - the reachability of the quantities is.

Our side's series owner for the RSVP statistics is `<node>.rsvp`; the reference's hierarchical name
for a probe that names a module is `<subnet>.<node>.<module>.<group>.<statistic>`.

### Compared

| # | our key | reference pattern | dimension | exact? |
|---|---|---|---|---|
| 1 | `r1.rsvp \| RSVP.Path Messages Sent (packets/sec) \| sum-per-time` | `...r1.rsvp.RSVP.Path Messages Sent (packets/sec)` | packets/s | no |
| 2 | `r4.rsvp \| RSVP.Path Messages Received (packets/sec) \| sum-per-time` | `...r4.rsvp.RSVP.Path Messages Received (packets/sec)` | packets/s | no |
| 3 | `r4.rsvp \| RSVP.Resv Messages Sent (packets/sec) \| sum-per-time` | `...r4.rsvp.RSVP.Resv Messages Sent (packets/sec)` | packets/s | no |
| 4 | `r1.rsvp \| RSVP.Resv Messages Received (packets/sec) \| sum-per-time` | `...r1.rsvp.RSVP.Resv Messages Received (packets/sec)` | packets/s | no |
| 5 | `r2.rsvp \| RSVP.Total RSVP Traffic Sent (packets/sec) \| sum-per-time` | `...r2.rsvp.RSVP.Total RSVP Traffic Sent (packets/sec)` | packets/s | no |
| 6 | `r2.rsvp \| RSVP.Total RSVP Traffic Received (packets/sec) \| sum-per-time` | `...r2.rsvp.RSVP.Total RSVP Traffic Received (packets/sec)` | packets/s | no |
| 7 | `(global) \| RSVP.RSVP Control Traffic Sent (packets/sec) \| sum-per-time` | `RSVP.RSVP Control Traffic Sent (packets/sec)` | packets/s | no |
| 8 | `(global) \| RSVP.RSVP Control Traffic Received (packets/sec) \| sum-per-time` | `RSVP.RSVP Control Traffic Received (packets/sec)` | packets/s | no |
| 9 | `r2.rsvp \| RSVP.Number of Path States \| last` | `...r2.rsvp.RSVP.Number of Path States` | states | yes |
| 10 | `r2.rsvp \| RSVP.Number of Resv States \| last` | `...r2.rsvp.RSVP.Number of Resv States` | states | yes |
| 11 | `r2.rsvp \| RSVP.Number of Blockade States \| last` | `...r2.rsvp.RSVP.Number of Blockade States` | states | yes |
| 12 | `r1.rsvp \| RSVP.Number of Successful Requests \| last` | `...r1.rsvp.RSVP.Number of Successful Requests` | requests | yes |
| 13 | `r1.rsvp \| RSVP.Number of Rejected Requests \| last` | `...r1.rsvp.RSVP.Number of Rejected Requests` | requests | yes |

#1-#4 are the Path and Resv flows read at both ends of the LSP, which is the losslessness
statement: a Path sent by the ingress has to arrive at the egress, and a Resv sent by the egress has
to arrive at the ingress. #5 and #6 are the transit router's totals, which must equal its Path
received plus Resv received and its Path sent plus Resv sent - an accounting identity across the
two directions that neither endpoint's counter can assert. #7 and #8 are the network-wide globals,
which must equal the four local sums; the same accounting check at one level up.

#9-#13 are **levels, not flows**, so the reduction is `last` and not a rate, and the closed forms
are structural rather than temporal: at a transit router of a single LSP there is exactly one path
state and one reservation state, there are no blockade states at all, and the ingress has one
successful request and no rejected ones. Five small integers that must be exactly right, and which
would move under a whole class of state-machine defect - a path state torn down by a refresh, a
reservation counted twice, a merge that creates a second state.

`RSVP.Number of Blockade States` is in the list for a specific reason: **it is the one state
counter the reference does not write as 0 at initialisation**, and ours matches that - the other two
are written as 0 at init on both sides. That makes #11 a check on the *write discipline* as well
as on the value, which is the kind of agreement `sim/docs/validation.md` section 22 is about.

### Declared and not compared

| name | why not |
|---|---|
| `LSP.Traffic In (bits/sec)` / `(packets/sec)`, `LSP.Traffic Out (bits/sec)` / `(packets/sec)`, `LSP.Delay (seconds)`, `LSP.Utilization` | the data plane, unreachable: `ip` never invokes `mpls_mgr` (section 2 item 1). `LSP.Utilization` is additionally registered-but-never-sampled on our side, and `spec-mpls.md` section 26 item 14 records that its writer in the reference was never read |
| `LSP.Setup Time (seconds)` | **registered by a function nothing in `src/` calls**, so the series never appears in a run of ours (section 2 item 2). Attested in the install's `rsvp` process model. This is the statistic a signalling case most wants and the reason this specification asks for a fix before the case is written |
| `LSP.LSP Recovery Time (seconds)`, `LSP.Traffic Reroute Time (seconds)` | both attested, both written on our side - and nothing in this scenario fails, so neither side writes a sample. Recorded as evidence of a quiet network; a case that broke a link would compare them, and that case needs the fast-reroute gap closed first (`rsvp_handle_local_protection_request` is not implemented, so a bypass has to be configured into the NHLFE by hand) |
| `RSVP.Resv Conf Messages Sent (packets/sec)` | written on our side and zero here: no reservation confirmation is requested in this scenario |
| `RSVP.Resv Conf Messages Received (packets/sec)` | **has no writer anywhere on our side** (section 2 item 3) |
| the seven `Flows.*` names | `sim/docs/mpls.md` says they are registered but never sampled. They are not registered either - no registrar is called for any of them anywhere in `src/`. That is a second documentation defect this specification records |
| the five `VPN.*` names the install's MPLS manager declares - `VPN Delay (seconds)`, `VPN Load (bits/sec)`, `VPN Load (pkts/sec)`, `VPN Throughput (bits/sec)`, `VPN Throughput (pkts/sec)` | these are **dimensioned global** statistics keyed per VPN name, so no joined literal exists in the install; they were read out of the manager's declaration table. BGP/MPLS VPNs are out of scope (`spec-mpls.md` section 26 item 15), and the five exact names are recorded here because the spec names only two of them and a case must say which it does not compare |

## 5. The bands, and where each number comes from

* **#1-#8, the message rates**: `EquivalenceBand{.relative = 0.02}`, two per cent, and the
  derivation is the refresh arithmetic. Over a 300 s window at a refresh interval `T`, a router
  sends `300 / T` refreshes plus or minus one, depending on where the window edges fall relative to
  its own jittered phase. The phase is drawn once per node from a uniform half-interval, so the
  per-seed count takes one of two adjacent integers and the sample mean over twenty seeds estimates
  the fractional part. One whole message in 300 s is `T / 300` of the mean; at the intended
  cadence that is a few per cent, so the band has to admit the one-message quantisation and refuse
  two. **Two per cent is that threshold and nothing else**, and the case must set `T` such that
  `T / 300` lies between one and two per cent - which fixes the refresh interval rather than leaving
  it to taste, and is why it appears as a declared parameter in section 3 rather than as a default.
* **#9-#13, the state and request counts**: `EquivalenceBand{.absolute = 0.5}`. Each is a small
  integer; any disagreement is at least one whole state or request. The 0.5 rather than 0 is
  because a count arrives as a double through two converters.

Nothing here is formed as a difference of two absolute simulation times, so the `2 * ulp(duration)`
derivation that sizes the delay bands of `ptp-link-throughput-delay` has nothing to size - until
`LSP.Setup Time (seconds)` is fixed, at which point it would be the first number in this case to
need it. For the record, because the band should be on file before the statistic is:
`2 * ulp(500.005) = 2.3e-13` s, since 500.005 lies in [256, 512) and ulp there is `2^-44` =
5.684e-14. That is the band a setup-time comparison would carry, by the same argument as the
point-to-point case's 3e-14 - the reference forms such a quantity as the difference of two absolute
simulation times held as doubles, and ours as a difference of two int64 picosecond instants, which
contributes nothing.

## 6. What makes this case inconclusive rather than failing

* **Fewer than two replications on either side.**
* **A message rate inside the band but above the decidable limit** for twenty seeds, which is the
  ordinary cost of too few replications. The limit to write down before the capture is
  `band - t(0.95, df) * se(difference)`; with a one-message quantisation the per-seed spread is
  bounded and the limit is computable from the chosen refresh interval alone. It must be computed
  and recorded when the case is written, not after the capture - the rule of section 8 step 5.
* **A one-message difference on a minority of seeds.** This is the expected *shape* of a benign
  disagreement here, because the two sides' refresh phases are independent draws from independent
  generators, and it is exactly what the band is sized to absorb. A report that shows it should be
  read as the case working, not as a near miss.
* **An LSP that did not come up on one seed.** #12 would be 0 and #9-#11 would be 0 with it. The
  right report is inconclusive naming the seed, not a failure of thirteen numbers; and the first
  thing to check is `MPLS Parameters.Status`, whose default is Disabled on the reference side at
  both node and interface level.
* **Any non-zero `RSVP.Number of Rejected Requests`.** Nothing in this scenario should be rejected;
  a rejection means the two sides are signalling different reservations and nothing downstream is a
  comparison.

What would make it **fail**: a state count that differs, a request count that differs, or a message
rate outside two per cent with the difference test resolving it.

## 7. Randomness, and why the seed list matters more here than anywhere else

Two draws on our side, and **the reference has the same two sites and only those**:

* the weighted next-hop selector, one uniform draw per ingress packet, from the forwarding
  process's own stream. Unreachable in this case, because there is one LSP with one next hop - and
  unreachable anyway, because the data plane is not in the picture;
* the **RSVP refresh jitter**, one draw per node at a fixed point in initialisation, scaling the
  refresh interval. The reference's own site is at the same point in its initialisation, immediately
  before it registers its local statistics.

That second draw is why this is the case in the set where the sampling rule bites hardest. The
reference's seeding is affine in the seed, so an arithmetic seed list makes its first draw of every
run an arithmetic progression modulo the draw's support (`sim/docs/validation.md` 12.1) - and here
**that first draw *is* the refresh jitter on every node**, which is the quantity every one of
#1-#8 depends on. In `ospf-convergence` the lattice landed on a start time whose effect was diluted
by a protocol's own dynamics; here it would land directly on the phase of the cadence being counted.
So: a sampled list, fixed by something outside the project, declared in writing before the capture,
and `seeds_arithmetic_ok` left **empty** - this case has no honest way to fill it, because its
compared numbers are not deterministic on both sides.

## 8. What the case does not test

* **The entire data plane.** No label push, swap or pop is observed; no packet traverses the LSP in
  a compared number. Section 2 item 1.
* **LDP.** `LDP Parameters.Status` is left Disabled and `LSP Signaling Protocol` is RSVP. An LDP
  case is a separate one and needs two unknowns settled first: whether the reference counts the
  LDP PDU's fixed header bits in the simulated packet size (`spec-mpls.md` section 26 item 1), and
  which simulation attribute backs the RSVP efficiency mode (item 3). It also runs over a transport
  our side does not model (section 2 item 4).
* **Failure, protection and rerouting.** Nothing goes down. `LSP.LSP Recovery Time (seconds)` and
  `LSP.Traffic Reroute Time (seconds)` stay silent on both sides, and the fast-reroute gap stays
  untested.
* **CSPF.** With one LSP down a line there is one path and the constraint solver never chooses. The
  TE bandwidth counter, which lives in `mpls` on our side and in `ip` on the reference's
  (`spec-mpls.md` 24.2 item 4), is never contended.
* **Plain RSVP reservations.** Only RSVP-TE sessions are handled here; a plain reservation is
  counted and dropped, and the reference's two Resv-refresh sends of `spec-mpls.md` 15.7 part C do
  not exist on our side at all.
* **`MPLS_Config`'s parse.** The reference's configuration process model has no generated C in the
  extracted library (`spec-mpls.md` section 26 item 18), so our side fills its configuration
  structure directly and the parse is untested on both sides of the comparison.
* **VPNs, MPLS over ATM or Frame Relay, 6PE and DiffServ-TE.** Out of scope.
* **`LSP.Setup Time (seconds)`** - the one number that would summarise what this case is about.

## 9. The reference side, and the one thing that is genuinely unknown

By program, as always: an EMA generator `nlmpls.em.c` under `~/netlab-oracles/opnet/ema/`. The
install contains **no `.nt.m` network model anywhere**, so nothing can be adapted.

An MPLS scenario needs more objects than an OSPF or IS-IS one: four routers, the utility node
`mpls_config` (whose five promoted attributes are enumerated in `spec-mpls.md` 18.1), and **the LSP
path objects**. The last of those is the unknown, and it is worth stating as the case's main
reference-side risk: **an LSP path object's own attribute defaults are not in any process model
file** (`spec-mpls.md` section 26 item 5). They are not reachable by reading the model library, and
a generator cannot set what it cannot name. Reading them out of the GUI's attribute dialog, through
the VM, is a prerequisite of this case - and it is the same shape of problem as the one
`ptp-link-throughput-delay` hit when a link model's package list turned out not to be reachable
through the model-access API at all, which was solved by going at it from a different object. That
precedent is the place to start.

Note also that no node model in the install contains a promoted `mpls.MPLS Parameters` attribute:
`MPLS Parameters` is a **node** attribute, not a promoted module attribute, so the generator sets it
on the node and not on the module - which is the opposite of the rule every other case has had to
learn (a protocol's parameters are attributes of the *module*). Both forms exist in this
installation and a generator that assumes either one universally will fail silently.

Simulation attributes:

    -"IP Dynamic Routing Protocol" <the chosen IGP>
    -"LSP Signaling Protocol" 1
    -"LSP Start Time" <the declared value>
    -"CSPF Retry Timer" 45.0
    -"MPLS Configuration Log Message Limit" 64
    -"MPLS LDP Log Message Limit" 128

`LDP Discovery Start Time` is left at its -1.0 default, which is what keeps LDP discovery from ever
starting; it is listed in the case's note rather than passed, so that a reader knows the default was
read and relied on rather than overlooked.

## 10. What this case would add, and the three repairs it asks for first

Thirteen probe-channel statistics, all in the control plane. It would be the first comparison in the
project of a **signalling** protocol - every existing case compares either a link's physics, a
transport, an application or a routing protocol's tables - and the first to compare state counts
rather than flows.

Before it can be written, three repairs, in this order:

1. register `LSP.Setup Time (seconds)` from the production path, so the statistic a signalling case
   is really about exists at all;
2. give `RSVP.Resv Conf Messages Received (packets/sec)` a writer;
3. correct `sim/docs/mpls.md`, which says the setup time is written and the `Flows.*` names are
   registered, and neither is true.

And one thing that is **not** on that list, deliberately: the `ip` -> `mpls` invocation path. It is
the larger gap and it blocks the more valuable case, but it does not block this one, and a
specification that bundled them would make the reachable case wait for the unreachable one.
