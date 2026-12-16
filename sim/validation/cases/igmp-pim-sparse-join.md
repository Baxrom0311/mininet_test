# Case specification: `igmp-pim-sparse-join`

**This file is a specification, not case notes.** No `ValidationCase` for `multicast` exists, there
is no runner and no reference file of any kind. What follows is what the case will be, written
before any reference data exists.

Status: **specified, not yet measured.** `state = CaseState::Pending`.

**Clean room.** What is said below about the reference simulator is a statement about statistic
names, attribute names, registration mechanisms, process-model counts, default values and file
kinds - facts - read off the read-only installation at `/home/user/opnet_std/std/`. No source text,
comment or documentation prose of that installation appears here or anywhere under `sim/`.

---

## 1. What the case is

One multicast source, one rendezvous point, two multicast routers and two receivers. `s1` sends a
constant stream to one group; `rp` is the rendezvous point; `r1` and `r2` are routers, each with one
receiver host (`h1`, `h2`) on its own Ethernet segment. Both receivers join the group, so the shared
tree has two branches; the source registers with the RP and the RP joins back towards the source.
Nothing fails, nothing leaves, nothing is pruned.

The case compares the IGMP exchange between host and router, the PIM-SM control traffic between
routers, the PIM-SM register traffic between the first-hop router and the RP, and the multicast
packet counts the IP layer sees. It is the project's first case about a protocol whose job is to
**replicate**, and that is what it is really testing: a packet sent once and delivered twice, with
the two copies accounted for correctly at every layer that counts them.

## 2. Two configuration facts that decide whether the case measures anything

Both are properties of the shipped defaults, on both sides, and both would silently gut the case.

**`IGMP Sim Efficiency` defaults to Enabled, on both sides.** On ours it collapses every repeating
IGMP message to one, and - the part that matters more - it never starts the other-querier-present
timer, so a router that once heard a lower-addressed querier **stays a non-querier for the whole
run** (`sim/docs/multicast.md` 5.2). On the reference side it is a simulation attribute declared in
the IGMP host process model and read through the shared attribute cache, with the same default.
**A case that wants to compare IGMP traffic volume must set it Disabled on both sides**, and this
case does. With it enabled, the IGMP series are nearly flat on both sides and a passing comparison
would be a comparison of two silences.

**`PIM-SM Sim Efficiency` defaults to Enabled too**, as a simulation attribute in the install's
PIM-SM process model under its simulation-efficiency attribute group. Our module logs when it is
enabled, in those words, precisely because the full protocol dynamics are then not exercised. It is
Disabled here on both sides.

One further fact worth recording because it looks like it should matter and does not: with
`IGMP Sim Efficiency` enabled, a leave still emits **exactly one** group-specific query - correction
29.3 of `sim/docs/spec-ip-multicast.md`, which replaced an earlier acceptance test that said zero.
This case has no leave, so it does not depend on that; it is noted so a later leave case starts from
the corrected number.

## 3. The constraints the reference's own defects put on the scenario

`sim/docs/spec-ip-multicast.md` section 26.4 lists fifteen defects of the reference that this
project deliberately does **not** reproduce. Four of them bound what a comparison scenario may
contain, and the section's own closing paragraph states the operative rule. This case obeys it:

| constraint | why |
|---|---|
| **configure a group list, never an ACL** | 26.4a - an uninitialised outgoing-interface address - and the group-filter ACLs on RP rows are not applied on our side at all (open item 3, an `ip` gap). An ACL-configured RP row means the reference's behaviour is undefined and ours is simply different |
| **stay below 20 groups** | 26.4g - the reference's convergence handle array is a fixed twenty entries and is not bounds-checked. This case uses **one** group, which is comfortably inside it |
| **no node failure** | open item 12: a failed node's IGMP timers re-arm on our side where PIM's are cancelled and restarted, so the instants of the first post-recovery message differ. A failure case cannot compare IGMP timing exactly |
| **no group-specific query or leave while a router is in its membership-checking state** | 26.4m - the reference *ends the run* there, where we log and ignore. No leave in this scenario, so it is out of reach |
| **place a join away from a query** | corrections 29.10 and 29.11. Two of the module's own acceptance tests needed the same |

Two deviations that are *not* avoidable and that the case has to declare:

* **26.3e, the subinterface Hello interval.** The reference's default is 30 ms; ours is 30000 ms,
  and unlike 26.3a-c **there is no switch for it**. No subinterface is configured here, so it is out
  of reach in this scenario - but a reader should know the escape hatch does not exist.
* **Correction 29.2: the TTL is never decremented on the multicast path.** On both sides. So no
  hop-count quantity is available and none is compared.

## 4. The topology and configuration, parameter by parameter

| parameter | our side | reference side | why they correspond |
|---|---|---|---|
| nodes | `s1` (source host), `rp`, `r1`, `r2` (multicast routers), `h1`, `h2` (receiver hosts) | `ethernet_wkstn_adv` for the three hosts, `ethernet_slip8_gtwy_adv` for the three routers | the workstation model names the IGMP host process, carries `IGMP Parameters` and `IP Multicasting`, and promotes exactly the four `IGMP Host` statistics; the gateway promotes the four `IGMP Router` ones, all eight `PIM-SM` ones and the IP-level multicast rows. Both verified by reading their promotion blocks |
| links | `s1`-`r1`... no: `s1` on `r1`'s LAN; `r1`-`rp` and `rp`-`r2` point-to-point; `h1` on `r1`'s LAN, `h2` on `r2`'s LAN | 10BaseT segments for the two LANs, `PPP_DS1` for the two router links | the LANs are what make IGMP a real exchange: a query is a multicast to a segment and a report is a multicast back, and on a point-to-point link the suppression rules are vacuous |
| group | one, `232.1.1.0`... one group address in 232/8 (source-specific range is deliberately **not** used; a plain group in 239/8 is used instead, so that the shared tree and the register mechanism are both exercised) | the same, in the group list | one group keeps the case under the twenty-entry bound of section 3 with nineteen to spare |
| RP | `rp`, configured statically in the group-to-RP table on every router | `IP Multicast Group-to-RP Table` and `Configuration.IP Multicast RP Configuration` | **static, not bootstrap.** The bootstrap mechanism has three reference defects (26.3a, 26.3b, 26.3c) that our side reproduces only under a switch, and a case should not route its RP choice through three switched deviations when a static table makes the same tree |
| `Multicast Routing` | Enabled on the three routers | `IP Multicasting.Multicast Routing` Enabled | read once by the reference's IP dispatch; it is what makes the node a multicast router and what creates the PIM-SM process at all - **PIM-SM appears in no node model in the install**, it is created dynamically |
| `Multicast Mode` on the hosts | enabled | `IP Host Parameters.Multicast Mode` | on a host the IGMP bit is a copy of the multicast bit |
| source traffic | constant 1000-bit packets every 100 ms, from a `simple_source` | the workstation's generator, `Packet Size` `constant (1000)` in bits, `Packet Interarrival Time` `constant (0.1)` | constant on both sides so that every multicast packet count in section 5 is exact. The `mm1-queue` capture established that the standard source's `Packet Size` is in **bits** with a default of `constant (1024)`, where the bursty source's attribute of the same name is in bytes - the single most expensive unit trap in this installation |
| joins | `h1` and `h2` join at 20 s and 25 s | `Application: Multicasting Specification` on the two workstations | two different instants, deliberately: a second join to a group the router already forwards is a different code path from the first, and if both joined at once the case could not tell them apart. Both are placed away from a query instant (section 3) |
| source start | 40 s | `Start Time` 40 | after both joins, so the tree exists before the first packet and the case measures a steady state rather than a race. A source-before-join case is a different one and would be about the register mechanism's transient |
| `IGMP Sim Efficiency` | **Disabled** | `-"IGMP Sim Efficiency" 0` | section 2 |
| `PIM-SM Sim Efficiency` | **Disabled** | `-"PIM-SM Sim Efficiency" 0` | section 2 |
| `IP Dynamic Routing Protocol` | n/a | set, so the unicast routes the RPF check needs exist | PIM's reverse-path check reads the unicast table. Our `McastSetup::use_ip_fib` makes it read the real `ip` module's FIB, so both sides do the same thing - but only if there is a unicast routing protocol to fill it. Static routes would do as well and are the safer choice: they remove a whole protocol from the comparison |
| window | `warmup_s` 60.005, `duration_s` 360.005 | `-duration 360.005` | the joins and the source start are all before 60 s, so the window is the steady state: a periodic source, a periodic query, a periodic Hello and a periodic join refresh. 300 s is a whole number of each of those intervals, so every count in it is exact apart from where the jittered report lands (section 8). The 5 ms offset keeps both edges off whole seconds and off every write instant of the 100 ms source |
| `partitions` / `threads` | 2 / 2 | n/a | the gate exercises the parallel engine |
| seeds | 20, sampled | the same 20 | two draws on our side and two on theirs (section 8), neither of them sharable, so the report-timing-dependent numbers are distributional. **Not** an arithmetic ladder |

## 5. The statistics compared, by registered name and dimension

Twenty of our twenty-four multicast statistic names are attested **verbatim** in the installation,
in its IP dispatch, IGMP host, IGMP router-interface and PIM-SM process models and their C bodies.
Four are not, and the reason is a real composition mismatch rather than a wrong name - see below.

### Compared

| # | our key | reference pattern | dimension | exact? |
|---|---|---|---|---|
| 1 | `h1.igmp \| IGMP Host.IGMP Traffic Sent (packets/sec) \| sum-per-time` | `...h1.<igmp module>.IGMP Host.IGMP Traffic Sent (packets/sec)` | packets/s | no |
| 2 | `h1.igmp \| IGMP Host.IGMP Traffic Received (packets/sec) \| sum-per-time` | `...h1.<igmp module>.IGMP Host.IGMP Traffic Received (packets/sec)` | packets/s | yes |
| 3 | `h1.igmp \| IGMP Host.IGMP Traffic Sent (bits/sec) \| sum-per-time` | `... (bits/sec)` | bits/s | no |
| 4 | `r1.<mcast> \| IGMP Router.IGMP Traffic Sent (packets/sec) \| sum-per-time` | `...r1.<igmp module>.IGMP Router.IGMP Traffic Sent (packets/sec)` | packets/s | yes |
| 5 | `r1.<mcast> \| IGMP Router.IGMP Traffic Received (packets/sec) \| sum-per-time` | `...` | packets/s | no |
| 6 | `r1.<mcast> \| PIM-SM.PIM-SM Control Traffic Sent (packets/sec) \| sum-per-time` | `...r1.<pim module>.PIM-SM.PIM-SM Control Traffic Sent (packets/sec)` | packets/s | yes |
| 7 | `r1.<mcast> \| PIM-SM.PIM-SM Control Traffic Received (packets/sec) \| sum-per-time` | `...` | packets/s | yes |
| 8 | `r1.<mcast> \| PIM-SM.PIM-SM Control Traffic Sent (bits/sec) \| sum-per-time` | `...` | bits/s | yes |
| 9 | `(global) \| PIM-SM.PIM-SM Control Traffic Sent (packets/sec) \| sum-per-time` | `PIM-SM.PIM-SM Control Traffic Sent (packets/sec)` | packets/s | yes |
| 10 | `r1.<mcast> \| PIM-SM.PIM-SM Register Messages Sent (packets/sec) \| sum-per-time` | `...` | packets/s | yes |
| 11 | `rp.<mcast> \| PIM-SM.PIM-SM Register Messages Received (packets/sec) \| sum-per-time` | `...` | packets/s | yes |
| 12 | `s1... r1.<mcast> \| IP.Multicast Traffic Received (packets/sec) \| sum-per-time` | `...r1.ip.IP.Multicast Traffic Received (packets/sec)` | packets/s | yes |
| 13 | `r1.<mcast> \| IP.Multicast Traffic Sent (packets/sec) \| sum-per-time` | `...r1.ip.IP.Multicast Traffic Sent (packets/sec)` | packets/s | yes |
| 14 | `r2.<mcast> \| IP.Multicast Traffic Sent (packets/sec) \| sum-per-time` | `...r2.ip.IP.Multicast Traffic Sent (packets/sec)` | packets/s | yes |
| 15 | `r1.<mcast> \| IP.Multicast Traffic Dropped (packets/sec) \| sum-per-time` | `...r1.ip.IP.Multicast Traffic Dropped (packets/sec)` | packets/s | yes - exactly 0 |
| 16 | `r1.<mcast> \| PIM-SM.Router Convergence Activity [0] \| count` | - | events | yes |

The owner `<mcast>` is `<node>.<module>` for whichever module carries our multicast root process; the
case fixes the module name when the runner is written. The reference side's module differs per
statistic group, because the IGMP host, the IGMP router interface and PIM-SM are three separate
processes there, and the five-part pattern names the module - which is the one mistake that makes a
pattern match nothing.

Three things about this list need arguing.

**#12, #13 and #14 together are the replication statement, and they are the point of the case.**
`r1` receives one copy per source packet and sends one copy per source packet (to the RP, down the
shared tree, with `h1`'s own copy going out on the LAN); `r2` sends one copy to `h2`. The ratio of
those three numbers is what a multicast forwarder is for, and no single statistic asserts it. At a
constant 10 packets/s source over a 300 s window the counts are whole numbers on both sides and the
comparison is exact.

**#15 must be zero.** Nothing in this scenario should be dropped: there is no RPF failure, no
TTL expiry (the TTL is never decremented at all - correction 29.2), no unknown group. A non-zero
drop on either side means the trees are not the same, and the rest of the comparison would then be
comparing two different forwarding states while looking plausible. A statistic whose expected value
is zero is the cheapest control there is.

**#16 is a count of convergence *triggers*, not a duration, and it is compared only as a count.**
Our side registers `PIM-SM.Router Convergence Activity` locally and dimensioned, with the index
assigned per node in **first-seen order** - which is what the code does (`src/pim.cpp`), against
section 26.7 of the spec, which says group-address order, and with `sim/docs/multicast.md` section
10 and correction 29.8 both agreeing with the code. **That inconsistency in the spec has to be
resolved before this target is written**, because with one group the index is 0 either way and the
case would pass without settling it - which is worse than leaving the target out. It is in the list
with that condition attached, and if the resolution is not made it comes out.

### Declared and not compared

| name | why not |
|---|---|
| `IP Interface.Multicast Traffic Sent (bits/sec)` / `(packets/sec)` / `Received (bits/sec)` / `(packets/sec)`, each with `" on " + <iface>` appended | **a composition mismatch, measured.** The reference registers these through its dimensioned-statistic service with the **group and base name as separate arguments** - group `IP Interface`, base name `Multicast Traffic Sent (bits/sec)`, dimension the interface's full name - and then renames to a template of base name, `" on "`, full name. Its node models promote them with the group field `IP Interface` and the *un-prefixed* base name. So the reference's final series name is `Multicast Traffic Sent (bits/sec) on <iface>` under group `IP Interface`, and **ours is the single literal `IP Interface.Multicast Traffic Sent (bits/sec) on <iface>`**. A target that compares these must split owner and name on our side or it will match nothing. Our own `spec-ip-multicast.md` 23.3 states the base names *with* the prefix, which is an error in the spec that this specification records. |
| | **and even with the split, they are not comparable**, because of open item 8: the reference adds its analytically modelled background utilisation into *these same four statistics*, and we model no background traffic at all. Two numbers under one name, one of which contains a term the other cannot have |
| `PIM-SM.Network Convergence Duration (sec)`, `PIM-SM.Network Convergence Activity` | both names attested in the install's PIM-SM support file, both declared in our `node.hpp`, **and neither is registered on our side** - the convergence service they would come from does not exist in `sim/modules/results` (open item 1, correction 29.8). A reduction over an empty series is an error and must stay one |
| `PIM-SM.Router Convergence Duration` | registered and dimensioned on our side; a *duration* sample is the length of an interval delimited by the reference's own convergence package, whose rule has no equivalent here. The same refusal `rip-convergence`, `eigrp-line-convergence` and `isis-l1-l2-convergence` all make |
| | also: the four PIM-SM convergence names appear in **no node model anywhere in the install**, unlike OSPF's, EIGRP's, BGP's and RIP's `Router Convergence Activity` / `Duration`, which *are* promoted. Whether they are selectable as probes on the reference side at all is **unverified**. Plan for them not to be |
| `IP.Multicast Traffic Dropped (bits/sec)` | registered on both sides; it is #15 weighted by bits and adds nothing when #15 is zero |
| the install's `IPv6.Multicast Traffic Sent` / `Received (packets/sec)` | a different wave |
| anything `arp` would contribute | the Ethernet segments mean ARP is in the path on the reference side. See `arp-resolution-latency.md`: ARP registers no statistic on either side, and at stock defaults its efficiency mode means there are no ARP frames at all. It is left at that default here, so ARP contributes nothing to any compared number - which is a thing to *verify* in the first capture rather than assume, because an ARP exchange on the LAN would show in #5 |

## 6. The bands, and where each number comes from

Three classes, three derivations.

* **The exact counts (#2, #4, #6-#15)**: `EquivalenceBand{.absolute = 1e-9, .relative = 1e-12}`,
  the suite's standing band for a rate that is an exact integer count divided by an exact window
  length. The counts are whole numbers of queries, Hellos, join refreshes, registers and source
  packets; the window is 300 s; both are exact in binary. The band sits nine orders above the one
  rounding and far below one packet in 300 s (3.3e-3 packets/s). `ip-forward-chain` and
  `eth-switched-lan` use the same band for the same shape of number.
* **#15 specifically**: the absolute floor is what carries it. A purely relative band collapses to
  nothing against a reference of zero and the harness reports that as inconclusive with the advice
  to add a floor; 1e-9 is that floor, declared before the capture.
* **The report-timing-dependent rates (#1, #3, #5)**: these depend on how many IGMP membership
  reports each host sends, which depends on where its drawn report delay falls relative to the next
  query - two draws from two generators that cannot be made to agree (section 8). The count per
  window is therefore one of two adjacent integers per seed. The band is sized the way
  `mm1-queue`'s are: **four times the standard error of the difference of the two twenty-run
  means**, rounded up. With a one-report quantisation over a 300 s window at the configured query
  interval the per-seed spread is bounded by one report, so `se(difference) = sqrt(2) * sd / sqrt(20)`
  with `sd <= 0.5` reports, giving `se <= 0.158` reports and a band of `4 * 0.158 = 0.63` reports -
  which is **one report rounded up**, i.e. the band admits a one-report difference and refuses two.
  Expressed as a rate over 300 s that is 3.3e-3 packets/s; expressed relatively it depends on the
  query interval and is to be written as an absolute band for that reason. **That number is a
  prediction from the quantisation and not from a measured spread**, and the rule of section 8
  step 5 applies: if the first capture shows a wider spread, the answer is more seeds, not a wider
  band.
* **#16**: `EquivalenceBand{.absolute = 0.5}` if it is compared at all - a count of trigger events,
  where any disagreement is at least one whole event.

## 7. What makes this case inconclusive rather than failing

* **Fewer than two replications on either side.**
* **#1, #3 or #5 inside the band but above the decidable limit**, `band - t(0.95, df) * se`, which
  with the figures above is about 0.3 reports at twenty seeds. A difference of half a report per run
  is exactly the ambiguous region and is the honest cost of two unsharable generators.
* **A non-zero `IP.Multicast Traffic Dropped` on either side.** Report inconclusive naming the
  count: the forwarding states differ and nothing downstream is a comparison.
* **An IGMP series that is nearly flat.** That is the signature of `IGMP Sim Efficiency` still being
  Enabled on one side, and it is a configuration failure dressed as agreement. The case should
  assert a minimum report count per window as a sanity condition, not read a low number as a pass.
* **The `PIM-SM.Router Convergence Activity` index question of section 5 being unresolved.** With
  one group the index is 0 under either rule, so a pass there settles nothing; the target is
  reported but its verdict carries that caveat, or it is removed.
* **Any sign of ARP traffic on the LAN segments.** It would land in #5 and would mean the ARP
  efficiency default was not in force on one side.

What would make it **fail**: a replication ratio that differs (#12 : #13 : #14), a PIM control or
register count that differs, a drop on one side only, or an IGMP report count differing by two or
more per run. Those are statements about IGMP and PIM.

## 8. Randomness

**Ours, two draw sites:**

* the IGMP host's report delay, one draw per group per query, composed as
  `max_resp - uniform(max_resp)` so the result lies in `(0, max_resp]` and is never zero, from the
  **per-process stream**;
* the PIM register-suppression jitter, `0.5 + uniform01()`, from a named generator seeded from
  module and node with a substream per `(G, S)` and draw count - **deliberately not the reference's
  stream**, because the reference's is one file-static generator shared by every PIM-SM process in
  the image and a shared stream cannot be made deterministic under partitioning
  (`spec-ip-multicast.md` 26.7, "required for determinism").

**Theirs, the same two quantities and a structurally different arrangement:** its IGMP host process
has exactly one uniform draw, from the host process's own stream, over `(0, max resp time / 10]`;
its PIM-SM register-suppression jitter is one uniform over `(0.5, 1.5)` loaded on first use into a
**file-static** generator - one stream for the whole image. The IGMP router-interface and
router-group processes and both support files draw nothing at all, and neither does ours.

**Consequence, stated plainly:** every quantity downstream of an IGMP report or a register
suppression is distributional and cannot be exact; everything else - Hello and Join/Prune counts and
sizes, the tree shape, the DR election, the RP selection, the forwarding copy counts - is exactly
comparable. The compared set in section 5 is split along exactly that line, which is why #1, #3 and
#5 carry a different band from the rest.

One difference in the IGMP draw's **support** is worth flagging as a risk the capture must settle:
ours draws over `(0, max_resp]` and the spec records the reference's as over
`(0, max resp time / 10]`. If that factor of ten is real, the two sides' report delays have
different distributions, the number of reports per window differs systematically rather than by
quantisation, and #1, #3 and #5 come out of the compared set. **This has to be checked against the
first capture's report instants before those three are read as a verdict.**

## 9. What the case does not test

* **Leaves, prunes and the switch to a shortest-path tree.** Nothing leaves and nothing prunes, so
  the group-specific query path, the membership-checking state and the SPT switchover are all
  untouched. The reference *ends the run* on a group-specific query in its membership-checking
  state (26.4m), which is exactly why a leave case needs its own design rather than one more
  parameter here.
* **Assert.** Neither side has it on our side at all (open item 4) and no switch exists for one; the
  topology is built so that no segment has two forwarders, which is also why acceptance 41 of the
  module's own suite is a white-box test (open item 6 - two forwarders on one segment cannot be
  produced by PIM's own rules).
* **Bootstrap RP election.** Static RP configuration, for the reason in section 4: the bootstrap
  path runs through three switched reference defects.
* **Subinterfaces.** Unreachable on our side (open item 5, spec 28.12) and carrying an
  unswitchable Hello-interval deviation (26.3e).
* **Group filters and ACLs**, which our `ip` does not apply (open item 3).
* **Background traffic**, which the reference adds into four statistics we therefore cannot compare
  (open item 8).
* **Scale.** Acceptance 53 of the module's own suite is a six-router chain where the spec asks for
  fifty routers and two hundred receivers (open item 7); this case is smaller still, by design, and
  proves nothing about scale.
* **IGMP timing after a node failure** (open item 12) or anything about failure at all.
* **The two network-wide convergence series** and the per-interface quartet, for the reasons in
  section 5.

## 10. The reference side, and what has to be settled first

By program: an EMA generator `nlmcast.em.c` under `~/netlab-oracles/opnet/ema/`. The install has
**no `.nt.m` network model anywhere**, so nothing can be adapted.

Attributes the generator has to set, all read off the install: per router `IP Multicasting`
(`Multicast Routing`, `Multicast Routing Protocol`, `Start Time`, and per-interface `Status`),
`IGMP Parameters` (router-wide plus `Interface Information`), `PIM Parameters`, the
`IP Multicast Group-to-RP Table`; per host `IP Host Parameters.Multicast Mode` and
`Application: Multicasting Specification`. Two independent interface bits exist on the reference
side - multicast-enabled and IGMP-enabled - and a scenario that sets one and not the other gets a
quiet half-configuration.

Simulation attributes:

    -"IGMP Sim Efficiency" 0
    -"PIM-SM Sim Efficiency" 0
    -"IP Dynamic Routing Protocol" <the chosen IGP, or static routes>

Three things to settle before the capture rather than during it:

1. the factor-of-ten question about the IGMP report-delay support (section 8);
2. the `PIM-SM.Router Convergence Activity` index-order inconsistency in our own spec (section 5);
3. whether the four PIM-SM convergence names can be named in a probe file at all on the reference
   side - they are promoted in no node model, unlike every other protocol's.

## 11. Why this case can nearly be written today

All five of the reference's multicast process models are implemented - IGMP host, IGMP
router-interface, IGMP router-group, PIM-SM and the custom routing protocol - plus one of our own,
`ip_mcast_dispatch`, which carries the multicast part of the reference's IP dispatch because our
`ip` module's dispatch is a separate process (correction 29.5). That is a structural *split*, not a
gap: six of ours against five of theirs, covering the same work.

`McastSetup` and `set_mcast_setup` are the configuration seam, and `use_ip_fib` makes the RPF check
read the real `ip` module's FIB. What is missing is mechanical: `netlab_multicast` is not on
`netlab_validate`'s link line, and the only topology material is `sim/modules/multicast/tests/mcastfix.hpp` -
a header-only test fixture with a network builder, a repeater standing in for a broadcast segment,
link pairs and a join/leave/source application model. It is in `tests/`, not `include/`, and it uses
mutex-guarded file-static registries. Either it is promoted into the module's public headers or the
case rebuilds the topology inline the way `case_ospf_convergence.cpp` does; **the second is the
right choice**, for the reason `eigrp-line-convergence.md` gives: a test fixture must stay free to
change.

One further thing our side would need before the comparison is complete rather than partial: the
per-interface statistic rename (open item 2), without which the four `IP Interface.*` names stay
uncomparable even after the background-traffic question is answered.
