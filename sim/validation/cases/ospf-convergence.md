# Case notes: `ospf-convergence`

The case itself is **data in code** (`sim/modules/validate/src/case_ospf_convergence.cpp`, which
also holds its runner and the topology table both sides are built from); this file is the long
form of its justification, which does not fit in a comment, plus the recipe for the reference
side.

## What the case is

Four routers in one OSPF area 0.0.0.0, joined by five point-to-point links, no shared segment and
no second area. Each router starts its OSPF process at a `uniform (5, 10)` s draw, brings three or
two interfaces up, forms an adjacency on each, exchanges databases and runs SPF. At **120 s** the
link between r2 and r3 fails from both ends and the network re-converges. The measurement window
is `[60.005, 240.005)` s, so it contains the whole re-convergence and none of the bring-up.

```
          l12  (10 Mbit/s, cost 10)
     r1 ------------------------------ r2
      | \                               |
      |  \  l13 (2.5 Mbit/s, cost 40)   |  l23 (6.25 Mbit/s, cost 16)   <-- fails at 120 s
      |   \                             |
      |    \-------------------------- r3
      |                                 |
      |  l41 (2 Mbit/s, cost 50)        |  l34 (5 Mbit/s, cost 20)
      |                                 |
     r4 ------------------------------- r3   (l34)
```

Runner: `ospf-convergence`, in the case's own file. Our side is built on the real `ip` module (one
`ospf`, one `ip_encap` and one `ip` module per node, wired as `sim/docs/spec-ospf.md` §17.3
describes), so the OSPF packets really travel through IP.

## Why this topology

* **Four routers, five links, one area.** Enough that a prefix is reachable two or three ways and
  that the failed link is *not* attached to the router whose traffic is compared, so the
  re-convergence at r1 is driven purely by flooding. Small enough to run 240 simulated seconds in
  under a second.
* **No shared segment, so no DR/BDR election.** That is a deliberate gap and it is listed in
  `not_compared_and_why`: a broadcast segment needs an Ethernet LAN on both sides, and on our side
  the only thing that joins several `ip` modules into one segment today is a *test-only* hub
  process in the ospf module's tests, not a model. Putting the real `ethernet` module under `ip`
  would make this case a test of two modules at once and of the ARP path between them. The
  election is covered by the ospf module's own acceptance tests 14-20 against the specification;
  it is not covered against the reference simulator by this case.
* **Every link rate divides the reference bandwidth exactly.** The OSPF auto cost is
  `floor(Reference Bandwidth / interface bandwidth)` and the reference bandwidth default is
  100 Mbit/s, so rates of 10, 6.25, 5, 2 and 2.5 Mbit/s give the costs 10, 16, 20, 50 and 40 with
  no remainder at all. That removes a whole class of near-miss from the comparison: a cost that
  came out of a rounding would agree or disagree for arithmetic reasons rather than modelling
  ones. It also side-steps one real difference between the two implementations, recorded below.
* **No equal-cost tie anywhere, before or after the failure.** A tie would make the installed next
  hop depend on the tie order of the shortest-path package, which `sim/docs/ospf.md` open item 1
  says was never established on the reference side. `tests/test_case_ospf_convergence.cpp` asserts
  the absence of ties rather than trusting it: for every source, every destination router is
  reached by exactly one incident link at the minimum, and no prefix has its two attachment
  routers at equal distance.

## Every parameter, and why it has that value

| parameter | value | why, and how it corresponds |
|---|---|---|
| routers | 4 | see above. Reference side: four `ethernet4_slip8_gtwy` nodes. Ours: four nodes each running `ospf` + `ip_encap` + `ip`. |
| links | 5 point-to-point | reference: five `PPP_DS1` duplex links with the `data rate` attribute overridden per link. Ours: a stream pair between the two `ip` modules. |
| `rate_l12_bps` … `rate_l13_bps` | 1e7, 6.25e6, 5e6, 2e6, 2.5e6 | the link `data rate` on the reference side; the IP interface `speed` on ours. Both sides derive the OSPF cost from it. |
| `reference_bandwidth_bps` | 1e8 | the `Reference Bandwidth` default (100 Mbps) on both sides, left at the default deliberately. |
| `prop_delay_s` | 1e-3 | the reference link's `delay` attribute, which for a **point-to-point** link is a propagation delay in SECONDS (the `Distance Based` symbol, which we do not use, is what makes it geometric; a *bus* link's `delay` is the per-metre figure instead - that difference cost the coax case a paragraph and is worth repeating). Ours: the stream delay. 1 ms is also what gives our side a lookahead, so the case can run on 2 partitions. |
| `fail_time_s` | 120 | inside the window and far from both ends: more than one dead interval (40 s) after the window opens and 120 s before it closes, so the convergence cycle it opens is complete inside the window and cannot be clipped. Reference side: a `Failure Recovery` node whose Link Failure/Recovery Specification fails the link named `l23` at 120 s. Ours: an interface-down event posted to both ends' `ip` modules, which is what the IP observer's own link-failure event does. |
| `start_lo_s` / `start_hi_s` | 5 / 10 | the `Start Time` default of an OSPF process is literally `uniform (5.0, 10.0)` s, and our side draws from the same distribution through the same distribution-string parser. This is the case's main source of randomness and the reason it needs seeds at all. |
| `hello_interval_s` | 10 | the default. The steady-state Hello timer is `now + HelloInterval + uniform (0, HelloInterval/10)`, so the mean gap is **10.5 s**, not 10 - which is most of why the traffic numbers are random. |
| `dead_interval_s` | 40 | the default. Nothing in this case waits for it: a point-to-point link failure is reported to OSPF by IP's own interface event, not detected by a missing Hello, so the re-convergence does not contain a dead interval. That is a property of this scenario and it is why the re-convergence time is 5 s and not 45 s. |
| `retransmit_interval_s` | 5 | the default. No retransmission happens in a lossless scenario; the parameter is pinned so the two sides cannot differ if one ever did. |
| `transmit_delay_s` | 1 | the `Interface Transmission Delay` default, which ages an LSA on flooding. Left at the default on both sides. |
| `spf_delay_s` / `spf_hold_s` | 5 / 10 | the `SPF Calculation Parameters` defaults with style `LSA Driven`. The delay is what the re-convergence duration measures; the hold time is inert here (the previous calculation is tens of seconds old when the link fails) and is pinned so that it stays inert on both sides. |
| `idle_timer_s` | 5 | the `Routing Activity Idle Timer`, the simulation attribute the shared routing-convergence package reads; 5 s is its fall-back. Set explicitly on our side, left at the fall-back on the reference side. |
| `ospf_stop_time_s` | 260 | `OSPF Sim Efficiency` is **enabled** with a 260 s stop time whenever the attribute is absent, which is the state of the reference scenario - so our side is configured the same way instead of switching efficiency off as the ospf module's unit tests do. The run ends at 240.005 s, so the stop time is never reached and the setting is inert; it is pinned so that lengthening the run cannot silently make the two sides differ. The runner refuses a duration past the stop time. |
| `mtu_bytes` | 1500 | the Ethernet MTU default. No OSPF packet in this scenario comes near it. |
| `duration_s` / `warmup_s` | 240.005 / 60.005 | the window `[60.005, 240.005)` holds exactly one convergence cycle (the failure's) and none of the bring-up: with the latest possible start at 10 s, the bring-up cycle closes within ~30 s. Both ends are offset by 5 ms off any whole second, which is step 4 of "adding a case" in `sim/docs/validation.md` - a window edge that coincides with a write instant is where a few picoseconds of the reference's own clock drift decide a whole sample. Here the Hello instants are jittered and so land nowhere in particular, which makes the offset cheap insurance rather than a necessity. |
| `seeds` | 1, 9001, … 73001 | ten widely separated seeds, the same list on both sides, so the replications are paired. Separated rather than consecutive for the reason measured on 2026-12-10 (`sim/docs/validation.md` §12). Unlike the coax case these seeds really are averaging: three of the eight numbers are random. |
| `partitions` / `threads` | 2 / 2 | the gate runs the parallel engine. `netlab-validate determinism ospf-convergence` reports **seven effective configurations** (1p/1t, 1p/2t, 2p/1t, 2p/2t, 2p/4t, 4p/4t, 4p/8t) with bit-identical numbers, so this case is also the first stochastic multi-partition protocol case. |

### Addresses

The reference simulator auto-assigns IP addresses, and a prefix is the name of a compared number,
so the two sides must agree on them. We do not reproduce the auto-addressing rule: the reference
**is** the oracle for the addresses, its own exported routing tables say what they are, and our
side is configured with the same literals (the table in `case_ospf_convergence.cpp`). If the
reference's assignment ever changes, the exported table says so and the table in the case is
edited; nothing is inferred.

### Router IDs

The `Router ID` default is `Auto Assigned`, which takes IP's router id - derived from the first
loopback or the first interface address. Our side sets the router id explicitly to the first
interface's address, which is the same rule applied by hand. **Nothing this case compares depends
on the value**: there is no DR election (no shared segment), no equal-cost tie to break and no
area boundary, and the router id does not enter a packet size, a cost or a timer. It does appear
in the LSA Link State IDs, which the case counts but does not read.

## What is compared, and what each number tests

| statistic | reduction | what it is | reference-side name |
|---|---|---|---|
| `r1.ospf` `OSPF.Traffic Sent (bits/sec)` | sum | the total size of every OSPF packet r1 sent in the window | `...r1.ospf.OSPF.Traffic Sent (bits/sec)` |
| `r1.ospf` `OSPF.Traffic Sent (bits/sec)` | count | the same series counted: exactly two samples per packet | the same |
| `r1.ospf` `OSPF.Traffic Received (bits/sec)` | sum | the total size of every OSPF packet r1 received | `...r1.ospf.OSPF.Traffic Received (bits/sec)` |
| `r2.ospf` `OSPF.Router Convergence Duration` | mean | the re-convergence cycle at an endpoint of the failed link | `...r2.ospf.OSPF.Router Convergence Duration` |
| `r1.ospf` `OSPF.Router Convergence Duration` | mean | the same cycle two hops away | `...r1.ospf.OSPF.Router Convergence Duration` |
| `harness` `OSPF.Router-LSAs in the area 0 database` | last | 4, read out of r1's database | derived; the reference side holds it in its link-state-database export |
| `harness` `OSPF.Network routes after re-convergence` | last | 4, the surviving link prefixes | derived; the reference side's exported routing table |
| `harness` `OSPF.Sum of route costs after re-convergence` | last | 160 | derived; the same export |

**Why both a sum and a count of one series.** Both models write every rate statistic as a value
followed by `0.0` at the same instant, so the sum of the values is a number of bits and the number
of samples is twice the number of packets. Comparing both separates a wrong *packet size* from a
wrong *packet count*; a bits-only comparison cannot tell them apart, and the Hello packet size
(352 bits plus 32 per listed neighbour) is exactly the kind of fact worth pinning.

**Why the convergence duration is the interesting timer.** The reference model does not measure
convergence itself: it registers with a routing-convergence package shared by all its routing
protocols, and signals one event per LSA installation. A cycle opens at the first event after a
quiet period and closes one `Routing Activity Idle Timer` (5 s) after the **activity time** of the
last event - and OSPF passes the routing table's *next scheduled SPF time* as that activity time,
not "now". So the duration is "from the first LSA installation of this disturbance to the SPF run
that settles it". Our side did not have this statistic; it was implemented for this case
(`sim/modules/ospf/src/convergence.cpp`, tests in `tests/test_convergence_stat.cpp`) and the
reference model's own OSPF example annotation agrees with what it produces: "the convergence
duration is 5 seconds, as most of it is the SPF calculation delay".

## The numbers, and where they come from

### Analytic (closed form)

`sim/validation/reference/ospf-convergence/analytic.ref`, five of the eight numbers:

| statistic | value | derivation |
|---|---|---|
| router-LSAs | 4 | one per router; a point-to-point network has no network-LSA, there is one area and no ABR or ASBR. |
| network routes after the failure | 4 | the five link prefixes less the failed link's. |
| sum of r1's route costs | 160 | 10 (l12) + 40 (l13) + 50 (l41) + 60 (l34). |
| re-convergence at r2 | 5 s | the SPF delay; see above. |
| re-convergence at r1 | 5 s | the same cycle; the two differ in when they start, not in how long they last. |

The three control-traffic numbers have **no** closed form and the case says so
(`StatTarget::no_closed_form`): the window holds 17 or 18 Hellos per interface depending on the
phase the random process start and the accumulated jitter happen to produce, so the sum is a
random variable whose expectation is an approximation. Writing that approximation into the
reference file would hand the comparison a band that cannot be justified.

Per-router converged costs, the whole table, recomputed by the case's own Dijkstra and checked
against a hand-written table in `tests/test_case_ospf_convergence.cpp`:

| from | l12 | l23 | l34 | l41 | l13 |
|---|---|---|---|---|---|
| r1 intact | 10 | 26 | 46 | 50 | 40 |
| r2 intact | 10 | 16 | 36 | 60 | 50 |
| r3 intact | 26 | 16 | 20 | 70 | 40 |
| r4 intact | 46 | 36 | 20 | 50 | 60 |
| r1 after | 10 | - | 60 | 50 | 40 |
| r2 after | 10 | - | 70 | 60 | 50 |
| r3 after | 50 | - | 20 | 70 | 40 |
| r4 after | 60 | - | 20 | 50 | 60 |

### Ours

`netlab-validate run ospf-convergence`, ten seeds, window `[60.005, 240.005)` s:

| statistic | mean | sd | spread |
|---|---|---|---|
| bits sent by r1 | 23296 | 271.5 (1.17 %) | 23104 … 23872 |
| sample writes by r1 | 115 | 1.41 | 114 … 118 |
| bits received by r1 | 23232 | 313.5 (1.35 %) | 22848 … 23616 |
| re-convergence at r1 and at r2 | 5.000000 | 0 | exactly 5 in all ten runs |
| router-LSAs / routes / cost sum | 4 / 4 / 160 | 0 | exact in all ten runs |

### Theirs

See `sim/validation/reference/ospf-convergence/opnet.ref` and §14 of `sim/docs/validation.md`.

## The reference side: how the scenario is built

Not in the GUI. `nlospf.em.c`, outside this repository with the reference tooling in
`~/netlab-oracles/opnet/ema/`, writes `NLOSPF-conv4.nt.m` (the network) and `NLOSPF-conv4.pb.m`
(the probe list) straight into the simulator's model directory:

```
nlospf.dev32.i0.em.x NLOSPF-conv4 1e7 6.25e6 5e6 2e6 2.5e6 l23 120
op_runsim -net_name NLOSPF-conv4 -duration 240 -seed <s> -probe NLOSPF-conv4 \
          -ov_file <tag> -log_file <tag> -noprompt -"IP Dynamic Routing Protocol" OSPF
```

What it builds, and the four things that had to be measured to build it:

1. **OSPF is not on by default.** The per-interface `Routing Protocol(s)` default of a router
   interface is **RIP**, so a scenario that does nothing gets RIP and no OSPF at all. The
   simulation attribute **`IP Dynamic Routing Protocol`**, when it is not `Default`, overrides
   every interface's setting, and it can be given on the batch runner's own command line -
   MEASURED: the same scenario runs 758 events without it and 5003 with
   `-"IP Dynamic Routing Protocol" OSPF`. That is the whole OSPF configuration: everything else
   is left at the model's defaults on purpose, and our side is set to the same defaults one by
   one.
2. **A point-to-point link's `delay` is seconds.** The pipeline computes the propagation delay
   from the link's `delay` attribute directly, and only falls back to geometry when the attribute
   carries the `Distance Based` symbol. A bus link's `delay` is a per-metre figure instead, which
   is the form the coax case needed; confusing the two would silently scale every delay by the
   link's length.
3. **The link failure is a node, and its two attributes have to be written the way the node model
   promotes them.** A `Failure Recovery` utility node with a one-row
   `Link Failure/Recovery Specification` (`Name` = the link object's name as a string,
   `Time` = seconds, `Status` = Fail) fails exactly one duplex link at exactly one time.

   The first version of the generator wrote that table and the link **never failed**, which is the
   trap `sim/docs/validation.md` §13 names ("the simulator silently discards a value for a
   promoted attribute it cannot match, which is a trap worth naming because the scenario then runs
   and produces plausible, wrong numbers"). MEASURED 2026-12-10 in the run's own statistics, which
   are the witness that settles it: with the first form, r1's `Traffic Sent` series holds nothing
   but 384-bit Hellos across t = 120 s and its `Router Convergence Duration` holds a single
   sample - the bring-up cycle at t = 33.97 s - and none at all afterwards, in a 240 s run whose
   specification says the link fails at 120 s. With the corrected form, the same scenario and the
   same seed send two 608-bit and two 800-bit packets at t = 120.0011 s and both compared routers
   report a cycle that closes at t = 125 s. Two mistakes, in one `Ema_Object_Attr_Set` list:

   * `Failure/Recovery Modeling` was declared as a toggle **with** a symbol map and set through
     `COMP_CONTENTS 1`. The installed node model promotes it from `failrec.Failure/Recovery
     Modeling`, whose own declared default is already `Enabled` (read from the process model's
     attribute declaration in the installation, which is also where `Status`'s two symbols
     `Fail`/`Recover` and the row's field names come from). So the right thing is not to set it at
     all, and the generator no longer does.
   * `Status` was set through `COMP_CONTENTS 1` against a symbol-mapped declaration. It is a plain
     toggle - data type 2, no symbol map - and is set with `COMP_TOGGLE EMAC_DISABLED`, which is
     `Fail`.

   Which of the two was decisive was not isolated further, because the cost of a controlled
   experiment is a whole VM round trip on a shared machine and the answer would change nothing:
   both forms were wrong against what the installation promotes, and the EMA attribute-setting
   call takes a varargs list, so a pair that fails can take the rest of the list - here the
   specification table itself - with it. Both are corrected, and each promoted attribute is now
   set in its own call so that one bad pair can only cost its own attribute.

   **What is NOT evidence here**, recorded because it misled this case once: reading the written
   model back with `nlgen` and looking for the attribute in the generated code. The generated
   program is ~250k lines and a promoted attribute appears in it far from its object's own
   `Ema_Object_Attr_Set` block (`"Link Failure/Recovery Specification", COMP_CONTENTS, obj [...]`
   near the end, not beside `"name", COMP_CONTENTS, "failrec"`), so "it is not in the object's
   block" says nothing at all. The run's own statistics are the witness.
4. **The routing tables come out of the IP module's own OT report.** The simulation attribute
   `IP Routing Table Export/Import` set to **1** makes every router write its IP common route
   table - destination and prefix length, next hop, interface name, **metric**, protocol and
   insertion time - into the run's `.ot` report file, which `op_res_to_xml` converts to text. 1 is
   `IP_RTE_TABLE_EXPORT` in the installed model's own header (0 = not used, 2 = import), and the
   OSPF process reads the same attribute. That channel is used in place of an `IP Attribute
   Config` node with `IP Route Table Export`: it needs no second utility node, no second promoted
   compound attribute and no file in the model directory to clean up, and it is the channel the
   `rip-convergence` case established. It is not a statistic and cannot go into `opnet.ref`, so
   the measured table is quoted below with its provenance instead.

The probe list carries one probe per compared statistic, every one with `capture mode "normal"` so
that the raw sample series is recorded rather than a bucket grid, plus the two global OSPF
statistics for cross-checking.

## Parameters that could not be made to correspond, and what that costs

1. **Transmission delay.** The reference's point-to-point links serialise a packet
   (`size / data rate`); our streams do not. The largest OSPF packet this scenario sends is an LS
   Update carrying four LSA bodies, under 900 bits, which on the slowest link (2 Mbit/s) takes
   **0.45 ms**. It can shift the instant at which a convergence cycle opens or closes by at most
   that, twice, so it bounds the difference in the re-convergence duration at 0.9 ms - which is
   the equivalence band this case declares for that number (1e-3 s), and 1/5000 of the quantity.
   It cannot move a compared *sum* at all, because a sum does not care when a packet was sent.
2. **The interface bandwidth's unit.** The reference reads the connected link's `data rate` in
   bit/s and then stores it as a whole number of **kbit/s** before OSPF divides the reference
   bandwidth by it; we keep bit/s. For a rate that is a whole number of kbit/s - which all five
   of this case's rates are - the two are identical. A rate of, say, 1 544 400 bit/s would give
   the reference `floor(1e8 / 1544000) = 64` and us `floor(1e8 / 1544400) = 64` as well here, but
   the truncation is real and a case with an odd rate could expose it. It is listed as an open
   item in `sim/docs/ospf.md` rather than hidden in this case.
3. **DR/BDR election** is absent from the topology, as explained above.
4. **The network-level convergence statistic** (`OSPF.Network Convergence Duration (sec)`) is
   deliberately not implemented on our side: it is a single object shared by every router in the
   network, i.e. mutable state touched from every partition, which `sim/CONTRACT.md`'s determinism
   rule does not allow us to copy directly - the same reason the LSA sequence counter is per
   router here. The per-router pair carries the same information for this case and is compared
   instead; the global one is captured on the reference side and kept in the staging text.

## Re-deriving the numbers

A fresh capture is `netlab-validate capture-reference ospf-convergence`. Re-deriving them from the
staged converter output needs no VM:
`netlab-validate parse-export --case ospf-convergence --out <file> <the ten staging files>`.
