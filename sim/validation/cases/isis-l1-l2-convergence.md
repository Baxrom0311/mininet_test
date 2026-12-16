# Case specification: `isis-l1-l2-convergence`

**This file is a specification, not case notes.** No `ValidationCase` for `isis` exists in
`sim/modules/validate/src/cases.cpp`, there is no runner and there is no reference file of any kind.
What follows is what the case will be, written before any reference data exists.

Status: **specified, not yet measured.** `state = CaseState::Pending`.

**Clean room.** What is said below about the reference simulator is a statement about statistic
names, attribute names, declaration counts, process-model counts and file kinds - facts - read off
the read-only installation at `/home/user/opnet_std/std/`. No source text, comment or documentation
prose of that installation appears here or anywhere under `sim/`.

---

## 1. What the case is

Four routers in one IS-IS level-1 area, over five point-to-point links, with one link failing
part-way through the run and the network re-converging. It is deliberately **the same shape as
`ospf-convergence`**: the same four-router five-link topology, the same `ethernet4_slip8_gtwy_adv`
node model on the reference side, the same `Failure Recovery` controller, the same break at 120 s.
Two link-state protocols compared over the same graph differ in the comparison by the protocol and
by nothing else, and `ospf-convergence` has already paid for the topology's justification, its
addressing and its cost arithmetic.

One thing makes an IS-IS case *better placed* than the OSPF one, and it is the reason to build this
case next rather than a second OSPF operating point: **IS-IS draws no random numbers.** A scan of
`sim/modules/isis/src` and `include` for a generator, a uniform draw or the word random returns
nothing at all; the one path that could draw is the `Start Time` distribution, whose default is
`constant (0.0)` and whose constant branch returns the parameter without touching the stream. The
reference is the same: its `isis` process model reads `Startup Parameters.Start Time` as a
distribution string and floors it, and the only other draw anywhere under its `isis/` tree sits on
a traffic-engineering path this project does not port. `ospf-convergence`'s control traffic is a
count of *jittered* Hellos and its seeds sweep the reference's first draw rather than sampling it
(`sim/docs/validation.md` 12.1), which is why its traffic p-values are nominal. **An IS-IS case has
no such weakness: with `Start Time` left at its constant default, every compared number is exact on
both sides.**

That is also this case's one hazard, and the case's own `description` must say so: a seed sample
with sd = 0 is indistinguishable from a capture in which the seed never reached the simulator.
`eigrp-line-convergence.md` section 1 meets the same problem and answers it by making one quantity
deliberately seed-sensitive. Here the honest answer is different and simpler, because IS-IS has no
jitter to lean on: the case declares `seeds_arithmetic_ok` with the argument the field exists for -
every compared statistic is deterministic on both sides, so the seeds prove reproducibility and no
distribution is estimated from them - and it carries **three** seeds rather than twenty, because
twenty would be twenty copies of one number on each side and would buy nothing. The reproducibility
claim is then carried where it belongs, by `netlab-validate determinism`, which compares bit for
bit across partition and thread counts.

## 2. A correction this specification has to make first

`sim/docs/spec-isis.md` section 18.1 states twice that the reference's `isis` process model
declares **no statistics of its own**, that its statistic interface is empty, and that there is no
global `ISIS.Traffic Sent (bits/sec)` - the last with an explicit note that an earlier draft had
listed one in error. **Both claims are wrong, and a case cannot be written on top of them.**

What was measured, and how:

* A plain string scan of the installation's `isis` process-model file prints nine statistic names
  outside its embedded C block, at file offsets in the 392-394 kB range. The spec's own method - a
  `strings` pass - finds them; the earlier conclusion appears to have come from searching only the
  C block.
* The declaration table was decoded and the decoding **cross-validated against a model whose answer
  is known independently**: the installation's `rsvp` process model, whose fifteen registration
  calls are countable in its C body and split 13 local / 2 global. Its table carries explicit count
  words of 13 then 2 in the same positions. The `isis` model's are **6 then 3**.
* So the reference declares six local statistics - `Router Convergence Activity` and `Router
  Convergence Duration` in group `ISIS`, and `Traffic Sent (bits/sec)` / `Traffic Received
  (bits/sec)` in each of the groups `ISIS` and `ISIS Process` - and three global: `Network
  Convergence Activity` and `Network Convergence Duration (sec)` in group `ISIS`, and **a global
  `Traffic Sent (bits/sec)` in group `ISIS`**, described in the file as the network-wide total.

We register that last name local-only. That is a one-line gap and this specification records it as
the first thing an `isis` case would need: **our `ISIS.Traffic Sent (bits/sec)` must also be
registered `OPC_STAT_GLOBAL`**, or the case's global target has no counterpart on our side.

What survives of the spec's conclusion, and it is the important half: **none of the nine is ever
registered by code under the installation's `isis/` tree.** There is no statistic-registration,
statistic-write or handle-declaration call anywhere in its twenty-two files. The four convergence
names get handles only through the shared routing-convergence package, and the five traffic
declarations produce **zero samples in any reference run**. So the design decision our module made -
that a default run matches the reference sample for sample, and that the sample count is zero - is
still right. What changes is the *reason*: it is not that the model declares nothing, it is that
nothing registers what it declares.

Two consequences for this case, both load-bearing:

1. **The four traffic statistics cannot be compared in a default reference run, because the
   reference writes none of them.** Our module gates its own writes behind the module attribute
   `write isis traffic stats` and that gate exists for exactly this reason. With the gate off, both
   sides write nothing and the comparison is an error against an error - the same situation
   `ptp-link-throughput-delay` records for its reverse direction, and it resolves the same way: it
   is evidence, not a comparison.
2. **A traffic comparison is therefore not part of this case at all.** What is left is the
   forwarding table, which is reachable, and which is the stronger evidence anyway.

## 3. The topology and configuration, parameter by parameter

| parameter | our side | reference side | why they correspond |
|---|---|---|---|
| routers | 4: `r1`..`r4`, all level-1 in area `49.0001` | 4 `ethernet4_slip8_gtwy_adv` nodes | the node model is verified to carry an `isis` module and its IS-IS promotion block; 145 node models in the install do, and this is the one `ospf-convergence` already uses, so the two reference scenarios stay structurally identical and the `Failure Recovery` node and link models are reused |
| links | 5 duplex point-to-point, the `ospf-convergence` graph | 5 `PPP_DS1` duplex links | five links over four routers gives one redundant path, so a single failure re-converges rather than partitioning |
| system IDs | `r<k>` gets `0000.0000.000<k>` | the same, set explicitly | the system ID is the tie-break for the designated intermediate system on a broadcast circuit and the identity in every LSP ID. Fixed explicitly on both sides so that nothing is auto-assigned and no comparison depends on allocation order |
| circuit type | point-to-point, level 1 only | the same | one level: no level-2 LSP, no attached bit, no inter-area leaking. Section 8 says what that costs |
| metric | the default wide metric, set explicitly per interface | the same | IS-IS metrics are configured, not derived from bandwidth, so unlike EIGRP's the link rate is decoration here. It is still pinned |
| link rate / delay | 1544000 / 0 | `data rate` 1544000, `delay` 0 set **numerically** | not `Distance Based`, which would make the nodes' grid positions the propagation delay |
| addressing | as `ospf-convergence` assigns it | the same | re-used so the two cases' tables are comparable with each other as well as with the reference |
| `Start Time` | `constant (0.0)` - the shipped default, written down | the same, floored by the reference at its own default start time | the case's determinism rests on this value and on nothing else, so it is declared rather than defaulted |
| `Isis_Sim_Efficiency` | our equivalent, set off | `-"Isis_Sim_Efficiency" 0` | the analogue of `RIP Sim Efficiency` 0 and `EIGRP Sim Efficiency` 0: an efficiency mode that quiets a protocol after its tables settle makes a post-break window silent |
| `Isis_Stop_Time` | n/a | set past `duration_s` | so the protocol is still running when the window closes |
| `Isis_Convergence_Quiet_Period` | 1.0 s, our default | **unsettled on the reference side** | see section 4: this is why the convergence statistics are not compared |
| `IP Dynamic Routing Protocol` | n/a | `IS-IS` | the per-interface `Routing Protocol(s)` default is RIP; this symbol is attested in the install's `ip_dispatch` process model's symbol list. Setting it is the whole configuration, exactly as for OSPF |
| `IP Routing Table Export/Import` | n/a | `-"IP Routing Table Export/Import" 1` | the OT routing-table channel, which is where every compared number in this case comes from |
| break | link `r2`-`r3` at 120 s | one `Failure Recovery` controller row | the same disturbance `ospf-convergence` uses, so the two protocols are compared against the same event |
| snapshots | converged at 100 s, final at `duration_s` | two runs per seed at `-duration 100` and `-duration 300.005` | the OT report is written at the end of the simulation and nowhere else (measured, section 16), so each instant needs its own run; the shorter is bit-for-bit the first part of the longer |
| window | `warmup_s` 150.005, `duration_s` 300.005 | `-duration 300.005` | nothing in this case is reduced over the window except through the table channel, which ignores it; the window is declared because the harness requires one, and it is placed after the break so that a future traffic comparison added to this case would see the post-break steady state. The 5 ms offset keeps both edges off whole seconds |
| `partitions` / `threads` | 2 / 2 | n/a | so the gate exercises the parallel engine, as `ospf-convergence` does |
| seeds | 3, with `seeds_arithmetic_ok` filled in | the same 3 | the argument is in section 1: every compared number is deterministic on both sides, so the seeds prove reproducibility and estimate no distribution. Three is the harness's floor for a ready case |

## 4. The statistics compared, by registered name and dimension

### Compared: the forwarding tables, and only those

| # | quantity | our side | reference pattern | dimension | exact? |
|---|---|---|---|---|---|
| 1-4 | the number of IS-IS rows in each router's **converged** table at 100 s | the FIB, read by the runner as a derived value | `op_res_to_xml -res <net>-DES-<n>.ot`, rows with `SrcProto` = IS-IS | routes | yes |
| 5-8 | the same at the **final** instant, after re-convergence | the same | the same | routes | yes |
| 9-32 | the **metric and outgoing interface** of every IS-IS row of every router, at both instants | the same | the same | metric / interface | yes |

That is the whole compared set, and the shortness of it is the point of section 2: with the
reference writing no traffic samples and both convergence statistics unsettled, the routing table
is what is left, and it happens to be the strongest evidence a link-state comparison can produce.
Twenty-four to thirty-two numbers of the kind `rip-convergence` built its reputation on - a metric
in a forwarding table, which has to agree exactly or not at all - are worth more than a dozen rates
whose definitions do not line up.

Reading the table at **two** instants rather than one is what turns the case from a statement about
SPF into a statement about re-convergence: the converged table is what the first full database
exchange produces, the final table is what the flood of a changed LSP and a second SPF produce, and
a protocol can get the first right and the second wrong.

### Declared and not compared

| name | why not |
|---|---|
| `ISIS.Traffic Sent (bits/sec)`, `ISIS.Traffic Received (bits/sec)`, `ISIS Process.Traffic Sent (bits/sec)`, `ISIS Process.Traffic Received (bits/sec)` | **the reference writes no sample to any of them in any run** (section 2). Ours writes them only when the module attribute `write isis traffic stats` is set. A reduction over an empty window is an error on our side and must stay one, so a target here is an error against an error. Recorded as evidence that both sides are silent, exactly as `ptp-link-throughput-delay` records its reverse direction |
| | **and even if both sides did write them, the numbers would not be comparable**, because deviation 3 and open item 2 of `sim/docs/isis.md` leave the wire size of a PDU unsettled: the PDU travels as bytes, the size is `8 * pdu_len + S`, and three independent readings of the reference give `S` in {0, `pdu_len`, `8 * pdu_len`} - a factor of nine between the extremes. We use `S` = 0. **No bits/sec comparison of IS-IS means anything until `S` is measured**, and measuring it is a prerequisite of, not a part of, this case |
| `ISIS.Router Convergence Duration`, `ISIS.Network Convergence Duration (sec)`, `ISIS.Router Convergence Activity`, `ISIS.Network Convergence Activity` | all four names are attested verbatim in the install - and the rule that delimits a convergence interval is the shared package's, which `sim/docs/isis.md` deviation 9 and open item 3 record as **ours**, exposed as the simulation attribute `Isis_Convergence_Quiet_Period` with a default of 1.0 s that was chosen here and not measured there. Two implementations of "how long did convergence take" that use different quiet-period rules do not measure the same quantity, and a t-test between them tests two definitions rather than two simulators. This is the same refusal `rip-convergence` makes about its two convergence statistics and the same one `eigrp-line-convergence` makes about its four |
| the install's global `ISIS.Traffic Sent (bits/sec)` | not registered globally on our side at all (section 2). It is the first thing to fix, and until it is fixed there is nothing to compare it with |
| LSP sequence numbers | **ours start at 1 and the reference's at 0** (deviation 2). Any direct comparison of a sequence number is off by one by construction. Nothing in this case reads one; a case that wanted to would have to compare `seq - 1` against `seq`, which is a comparison of an adjustment rather than of a protocol |
| the reference's OT *report titles* for its own IS-IS routing table | the install's IS-IS OT support file writes a report under a title naming the protocol and the instant. We have no OT code in `sim/modules/isis` at all and no equivalent report. The FIB rows this case compares come through the `ip` module's routing-table export, which is a different channel and the one the harness already parses |
| anything at level 2 | not configured here; section 8 |

## 5. The bands, and where each number comes from

Every compared number is an integer read through a converter on one side and out of a FIB on the
other.

* **#1-#8, the route counts**: `EquivalenceBand{.absolute = 0.5}`. Any disagreement is at least one
  whole route, so half a route separates "the same" from "not the same" with nothing in between.
  `tcp-transfer`'s convention for a count, and the 0.5 rather than 0 is because a count arrives as
  a double through two converters.
* **#9-#32, the metrics and interfaces**: `EquivalenceBand{.absolute = 1e-9}`, which is
  `rip-convergence`'s band for the same quantity. A metric is an integer in both simulators and the
  band is numerical noise in the conversion and nothing else. These agree exactly or not at all,
  which is why they are worth comparing.

There is nothing statistical in this case and no band here was or could be sized from a measured
spread. That is a property of the operating point, not an omission: section 1 establishes that
neither side draws a random number, and section 4 excludes every quantity that would have needed a
distributional band. **If a future reading shows a non-zero spread on either side, the case is
wrong about its own determinism and the first thing to check is the `Start Time` attribute**, which
is the only path by which either implementation can draw at all.

## 6. What makes this case inconclusive rather than failing

* **Fewer than two replications on either side.** Reachable, because a captured reference is one run
  per seed, and the harness refuses to turn one run into a verdict however deterministic the model
  is believed to be.
* **A non-zero spread on either side.** With three seeds and an asserted-deterministic model, any
  spread at all means the case's premise is broken; the right report is inconclusive with the
  spread named, and the investigation starts at `Start Time`.
* **An OT report with no IS-IS rows.** Either `IP Dynamic Routing Protocol` did not reach the run,
  or the per-interface `Routing Protocol(s)` default of RIP is still in force, or the converter
  wrote nothing at all - which it can do silently, with exit status 0 and no diagnostic, for a
  result-set name it does not like (section 16, measured, three captures lost to it). An empty
  table is never to be read as "no routes".
* **A table read at 100 s on which one side has not yet converged.** The instant is a guess made
  before measurement; it has to be replaced by one found on a duration grid, and pinned by an
  assertion in `tests/test_cases.cpp` the way `rip-convergence` pins its 95 s snapshot. Until then
  a disagreement at 100 s could be a timing difference rather than a routing difference, and must
  be reported as inconclusive.
* **A node failed by the kernel before the IS-IS start time**, which open item 7 records as
  undetected on our side. It cannot arise in this scenario - the break is at 120 s and the start
  time is 0 - and the case must be refused rather than run if that stops being true.

What would make it **fail**: a route count or a metric that differs at either instant, between two
simulators that both claim to run SPF over the same graph with the same configured metrics. That is
a statement about IS-IS and there is nothing else it could be.

## 7. Why this case can be written today, and what it needs

`isis` is, with `eigrp`, the best placed of the nine modules with no case:

* all **three** reference process models are implemented - `isis`, `isis_interface_fsm`,
  `isis_neighbor_fsm` - which is full parity with the installation's `isis/` tree;
* the test harness `netlab::isis::IsisNet` in `sim/modules/isis/tests/isisnet.hpp` builds each
  router as `ip` + `ip_encap` + `isis` with **real streams over the real `ip` module**, configured
  through `ip::apply_config` and `isis::apply_config` - the same shape `run_ospf_convergence` uses;
* `netlab::isis::register_models(net)` puts all three models and both packet formats into the
  registries.

Four mechanical additions, none of them a model change:

1. `netlab_isis` on the link line of `sim/modules/validate/CMakeLists.txt`.
2. `src/case_isis_convergence.cpp` and one `r.add("isis-l1-l2-convergence", ...)` line in
   `builtin_runners()`. The four nodes are built inline the way `case_ospf_convergence.cpp` builds
   its own, which does not include the `ip` test helper either; `isisnet.hpp` stays in the test
   target.
3. The case registered in `cases.cpp`, `--require-pass` raised.
4. The one-line statistic fix of section 2: register `ISIS.Traffic Sent (bits/sec)` globally as
   well as locally, so the gap is closed even though this case does not compare it.

And one change outside this repository: an EMA generator `nlisis.em.c` beside `nlospf.em.c` under
`~/netlab-oracles/opnet/ema/`.

## 8. What the case does not test

* **Level 2, and therefore everything inter-area**: no level-2 LSP, no attached bit, no route
  leaking, no level-1-2 router. One area is what keeps the table comparison a pure SPF statement,
  and it is also most of what makes IS-IS different from OSPF in practice. A second case with two
  areas is the one that would test it, and it is a different topology rather than a parameter
  change.
* **Broadcast circuits and the designated intermediate system.** Every link here is
  point-to-point, so the DIS election, the pseudonode LSP and the different Hello cadence of a LAN
  circuit are untouched. The system IDs are pinned anyway (section 3), so a future broadcast case
  inherits a tie-break whose inputs are already fixed.
* **Every bits/sec quantity**, for the two independent reasons in section 4: the reference writes
  no sample, and the PDU wire size is unsettled by a factor of up to nine.
* **Convergence timing**, for the reason in section 4.
* **The point-to-point circuit that keeps sending Hellos after its last neighbour dies**
  (deviation 5). The break at 120 s puts both ends of the failed link into exactly that state, so
  this case *reaches* the deviation - and cannot *see* it, because the only thing that would show
  it is a PDU count, which section 4 excludes. That is worth stating plainly: the case runs through
  a known deviation blind. Whoever adds a PDU-count comparison to this case should expect it to
  fail there, and should expect that to be correct.
* **The level-2 external-reachability TLV's length**, which open item 8 records as ours and
  unmeasured.
* **The route-update shape.** Open item 4 records that an IP route update on our side is a withdraw
  followed by an install, so a model watching FIB change events sees one extra pair per updated
  single-hop route. Nothing in this case watches change events - it reads two snapshots - but a
  case that compared `InsertTime` would walk straight into it, and `rip-convergence`'s issue R-V2 is
  the precedent for how that ends.
* **IPv6, traffic engineering, route maps and policies**, all structural or absent (deviations 10,
  11, 12).

## 9. The reference side: how the scenario would be built

By program. The install contains **no `.nt.m` network model anywhere** - the example-networks
directory holds one node model and a subdirectory of parallel-simulation models, and a search of
the whole tree finds zero network files - so there is nothing to adapt and no shipped scenario to
point at. `nlisis.em.c` writes `NLISIS4.nt.m` and `NLISIS4.pb.m` under one base name.

Because this case takes everything through the OT channel and nothing through the probe channel,
the probe file it writes can be minimal - but it must exist and be named, because the batch runner
records nothing at all unless it is given `probe` or `record_gstats`, and `capture_reference()`
refuses a case that declares neither. The honest choice here is `opnet_record_gstats = true` with
nothing global to record, which keeps the run legal and makes the emptiness visible rather than
implicit; the alternative, a probe file naming statistics the reference never writes, would produce
an export that matches nothing and `build_reference` would refuse it.

Simulation attributes:

    -"IP Dynamic Routing Protocol" IS-IS
    -"Isis_Sim_Efficiency" 0
    -"Isis_Stop_Time" <past duration>
    -"IP Routing Table Export/Import" 1

Two runs per seed at the two snapshot durations, three seeds, so six runs - the cheapest capture of
any case in this specification set.

## 10. What this case would add

Between twenty-four and thirty-two table-channel numbers and no probe-channel statistics at all -
which would make it the **first case in the catalogue whose entire evidence comes through the OT
routing-table channel**. `rip-convergence` compares sixty metrics *and* five traffic figures;
`ospf-convergence` compares traffic and a convergence duration; this one compares tables and
nothing else, because section 2 and section 4 establish that nothing else is comparable. A reviewer
should read that as the case being narrow rather than weak: every number in it is exact on both
sides, integral, and about the protocol's decisions.
