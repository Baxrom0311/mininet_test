# Reference disagreement register

Where this simulator and the reference disagree, by name, with both sides cited. One entry per
disagreement. **The list can only shrink**: `netlab_reference_findings_tests` parses this file and
fails if an entry is added without updating its count, if an entry loses a citation, or if the
declared count and the entries disagree. Closing a finding means deleting its entry, lowering the
count, and landing the test that makes the behaviour agree -- in one change.

## Where it came from

The clean-room rule was lifted on 2026-12-18 (`sim/CONTRACT.md`). The same day, five readings of the
reference's C against ours -- ospf, ip, atm, isis, bgp -- produced the first 43 entries. Before that
day a disagreement could only be found by measuring behaviour, so a difference that no simulation
exercises was invisible. Most of this register is that kind.

## How to read the status field

**VERIFIED** means both cited sides were read by hand, by the person recording the entry, after the
reading that produced it. Everything else is one reading's claim. The distinction is not
bureaucratic: on 2026-12-18 two claims of this project's own, written with the same confidence as
the rest, were wrong -- `atm.md` fact F12 and `spec-ethernet-arp.md` section 2. **Verify an entry
before acting on it.** Verifying one costs minutes; acting on a wrong one costs a wave.

Some entries record a case where **the reference is wrong and we are right** (O6 most clearly).
They stay in the register because 1:1 fidelity is the goal, but closing one is a decision with
reasoning attached, not a silent fix.

## Declared provenance

Some entries quote the reference's own comments verbatim, because a comment that states the
author's intent is better evidence than a paraphrase of it -- B1's "should happen for all withdrawn
routes, even if they did not make it to the local RIB (but made it into the MRAI delayed hash for
this connection)" is the clearest statement anywhere of why that list is not pruned. `CONTRACT.md`
allows this and asks that such overlap be declared rather than merely present, so: every quoted
string in this file is from the reference, is in quotation marks, and is followed or preceded by
the file and line it came from. `cleanroom_scan.py` inventories them -- 30 windows across the five
module trees as of this writing, all of them inside those quotations. No reference *code* is
reproduced here; what is reproduced is a citation, a comment, or a numeric constant.

## Declared count

    open findings: 42

## The findings

### V1 — the first SPF of a run is anchored to absolute zero, not to the seed

- **Module:** cross-module
- **Status:** open, VERIFIED
- **Reference:** `ospf_rte_table_v2.ex.c:2711`
- **Ours:** `sim/modules/ospf/include/netlab/ospf/model.hpp:273`
- **What differs:** The reference seeds `last_calc_time` to `-100000` with the comment "If we
  initialize it to 0, we will not schedule any calcs before 10s (hold time)". Ours default-
  initialises it to 0 and nothing ever assigns a negative value.
- **Observable:** With 0, the first calculation sees `elapsed` of about 7 s, so `spf_hold_time` of
  10 exceeds it and the next calculation is placed at `0 + 10` -- a grid anchored at absolute
  zero, giving exactly 30.000000 s in all twenty seeds. With `-100000`, `elapsed` is about 100007,
  the test is false, and the next calculation is `now + spf_delay`, which moves with the seed.
  **This is the root cause of recorded open item O-V2 in `ospf.md`**, which the document said
  still needed its own measurement.

### V2 — the built-in ToS profile classifies on 32*i where the reference uses the raw index

- **Module:** cross-module
- **Status:** open, VERIFIED
- **Reference:** `ip_qos_attr_def_support.ex.c:131`, `oms_qm.h:153-161`
- **Ours:** `sim/modules/ip/src/qos.cpp:52`
- **What differs:** The reference's generated default profile passes `(OmsT_Qm_Tos)queue`, the raw
  index 0..7. Ours builds `MatchRule{MatchKind::Tos, 32 * i, {}}`.
- **Observable:** The real ToS constants are 0/32/64/96/128/160/192/224, so the reference's own
  default profile does not use them -- it matches on 0..7. Every datagram marked with a real ToS
  value lands in a different queue here than there.

### V3 — atm.md fact F12 states a fatal error that is dead code

- **Module:** cross-module
- **Status:** closed by #117, VERIFIED
- **Reference:** `ams_atm_sw_v3.pr.c:192`, `:958-976`
- **Ours:** `sim/docs/atm.md` facts F12 and F14, open item 31
- **What differs:** `ams_atm_sw_port_buffer_priority_error` sits inside `#if 0 ... #endif`, its
  prototype at line 192 is commented out, and the only other occurrence of the name is its own
  `FIN(...)`. There is no live caller.
- **Observable:** Round robin is the reference's *default*, not its only scheme; Priority Queuing
  is supported and orders by configured Weight, not by service category. The document is
  corrected; what it was used to justify -- our strict priority between service categories --
  becomes finding A1.

### O2 — equal-cost inter-area paths through two ABRs are not merged

- **Module:** ospf
- **Status:** open, unverified
- **Reference:** `ospf_rte_table_v2.ex.c:1461`, `:4437`
- **Ours:** `sim/modules/ospf/src/spf.cpp:329`
- **What differs:** Ours keeps the first summary LSA and drops the second on `entry.cost <= cost`;
  the reference's test is `>`, so it adds the second as another next hop.
- **Observable:** Inter-area ECMP is lost, and which of the two ABRs survives depends on list
  order.

### O3 — Area Summarization ranges are never aggregated, and the hidden test reads the wrong area

- **Module:** ospf
- **Status:** open, unverified
- **Reference:** `ospf_rte_table_v2.ex.c:6109`, `:6134`, `:6221`
- **Ours:** `sim/modules/ospf/src/spf.cpp:484`, `sim/modules/ospf/src/root_proc.cpp:236`
- **What differs:** The reference emits one LSA per configured range at the maximum component cost
  and tests the hidden flag against the range's own area. Ours emits per-prefix LSAs and consults
  the destination area. `address_list` and `address_active` are written and never read.
- **Observable:** A configured hidden range does not suppress, and an aggregated range is
  advertised as its components.

### O4 — the retransmission purge on LSA install is router-wide, not area-scoped

- **Module:** ospf
- **Status:** open, unverified
- **Reference:** `ospf_lsa_v2.ex.c:1095-1130`, `ospf_area_v2.ex.c:578`
- **Ours:** `sim/modules/ospf/src/lsadb.cpp:65`, `:100`
- **What differs:** The reference purges within the area and keys on the instance that was
  removed, only when one was. Ours purges every area.
- **Observable:** An ABR holds one instance of a type-3 LSA per area under the same identity
  triple, so installing one cancels another area's pending retransmissions.

### O5 — the transit-network next hop comes from the neighbour table, not the LSDB

- **Module:** ospf
- **Status:** open, unverified
- **Reference:** `ospf_rte_table_v2.ex.c:782-880`
- **Ours:** `sim/modules/ospf/src/spf.cpp:143-152`
- **What differs:** The reference derives the hop from the network LSA with three guards; ours
  reads the neighbour table.
- **Observable:** Routes are missed on NBMA segments where no adjacency is listed, and hops are
  installed during a DR change that the reference refuses.

### O6 — type-4 LSAs are suppressed in a plain Stub area, which the reference does not do

- **Module:** ospf
- **Status:** open, unverified -- ours may be the better behaviour
- **Reference:** `ospf_rte_table_v2.ex.c:6003`, `:6184-6190`
- **Ours:** `sim/modules/ospf/src/spf.cpp:501`
- **What differs:** Ours tests `area.stubby()` and suppresses; the reference originates them in a
  plain Stub and only Totally Stub escapes.
- **Observable:** Ours is RFC 2328-correct and the reference is not. Recorded as a **decision to
  make**, not a defect to fix: 1:1 fidelity would mean reproducing the reference's behaviour here.

### O7 — the inter-area pass filters MaxAge and LSInfinity where the reference does not

- **Module:** ospf
- **Status:** open, unverified
- **Reference:** `ospf_rte_table_v2.ex.c:1008` (`ospf_rte_table_inter_area_rtes_add`), called from `ospf_area_v2.ex.c:686`
- **Ours:** `sim/modules/ospf/src/spf.cpp:309-310`
- **What differs:** An addition of ours, not recorded anywhere.
- **Observable:** An inter-area prefix is withdrawn up to one purge interval earlier here than
  there.

### I1 — LLQ polices at a percentage read as bytes per second, and its bucket defaults to zero

- **Module:** ip
- **Status:** open, unverified -- highest impact in this register
- **Reference:** `ip_qos_support.ex.c:3739-3764`
- **Ours:** `sim/modules/ip/src/qos.cpp:300-312`, `include/netlab/ip/qos.hpp:92`, `src/config.cpp:491`
- **What differs:** The reference converts the configured weight into a rate -- Relative `weight
  *= bw/800`, Absolute `*= 1/8`, Not_Used `= bw/8` -- and then sets `burst = 0.2 * weight` when
  none is configured. Ours treats the weight as a raw byte rate and leaves `burst_size` at 0.
- **Observable:** A bucket of 0 admits nothing, so every LLQ packet is dropped once the interface
  passes the 0.8 congestion threshold. The low-latency queue is the one that must not drop.

### I2 — a route whose next hop is not on a local network is rejected outright

- **Module:** ip
- **Status:** open, unverified
- **Reference:** `ip_cmn_rte_table.ex.c:469-575`, `:4522`
- **Ours:** `sim/modules/ip/src/fib.cpp:82-88`, `include/netlab/ip/routing_api.hpp:43`
- **What differs:** The reference inserts such a route and resolves it recursively per packet.
  Ours refuses it at insert.
- **Observable:** The ordinary BGP case -- a next hop reached through the IGP -- is simply absent
  from our table.

### I3 — the backup list tie-breaks the opposite way and a second offer mutates its stored distance

- **Module:** ip
- **Status:** open, unverified
- **Reference:** `ip_cmn_rte_table.ex.c:5739-5744`
- **Ours:** `sim/modules/ip/src/fib.cpp:167-172`
- **What differs:** Ours overwrites on equal distance; the reference keeps the incumbent.
- **Observable:** After a withdrawal the prefix is handed to a different protocol than there.

### I4 — an unroutable datagram is not counted as received and is charged no CPU service

- **Module:** ip
- **Status:** open, unverified
- **Reference:** `ip_rte_support.ex.c:1980`, `:2423`, `ip_rte_central_cpu.pr.c:292`
- **Ours:** `sim/modules/ip/src/forwarding.cpp:447-463`
- **What differs:** The reference writes the received statistic, enqueues the datagram and
  discards it after its service completes. Ours discards before the write.
- **Observable:** `IP.Traffic Received` undercounts, the CPU is not charged, and our own discard
  branch in `packet_send` is unreachable as a result.

### I6 — DWRR and MDRR serve a newly selected queue without re-checking the deficit

- **Module:** ip
- **Status:** open, unverified
- **Reference:** `oms_qm.ex.c:2519`, `:2637-2694`
- **Ours:** `sim/modules/ip/src/qos.cpp:489-497`, `:514`, `:528`
- **What differs:** The reference re-tests the deficit after selection and decrements by
  `ceil(bits/8)`; ours serves and decrements by `bits/8`.
- **Observable:** A packet larger than its quantum is served in the first round here and waits
  several rounds there.

### I7 — RED's idle decay is measured per queue, not per interface

- **Module:** ip
- **Status:** open, unverified
- **Reference:** `oms_qm.ex.c:2754`, `:3334`, `:3858`
- **Ours:** `sim/modules/ip/src/qos.cpp:245`, `:537`
- **What differs:** The reference measures time since the whole interface last went idle.
- **Observable:** Our average has decayed less, so we drop more. Identical for single-queue FIFO,
  which is why the unit tests pass.

### I8 — RED with no configured rows never drops

- **Module:** ip
- **Status:** open, unverified
- **Reference:** `ip_qos_support.ex.c:1581`, `:4659-4673`
- **Ours:** `sim/modules/ip/src/qos.cpp:272-281`, `src/config.cpp:173`, `include/netlab/ip/qos.hpp:76`
- **What differs:** The reference always synthesises a Best-Effort class at 32/64/10. Ours drops
  nothing when the profile is empty, and its struct defaults are 20/40 against the reference's
  32/64.
- **Observable:** A RED profile with no rows behaves as tail-drop-never here and as RED there.

### I9 — the load-balancing cache is cleared wholesale on every table change

- **Module:** ip
- **Status:** open, unverified
- **Reference:** `ip_cmn_rte_table.ex.c:4132-4165`, `:4435`
- **Ours:** `sim/modules/ip/src/fib.cpp:59`, `:523`
- **What differs:** The reference re-picks only when the matched entry pointer changed.
- **Observable:** Any unrelated routing update re-randomises every live flow's chosen path.

### I10 — an IS-IS datagram leaves 160 bits too large and its fragment header is 40 bytes

- **Module:** ip
- **Status:** open, unverified
- **Reference:** `ip_encap_v4.pr.c:449`, `:549`
- **Ours:** `sim/modules/ip/src/encap.cpp:250`, `:276`, `src/formats.cpp:222`
- **What differs:** The reference models the encapsulated data through bulk size with a zero-sized
  data field, and its fragment header is 20 bytes.
- **Observable:** A fragmented IS-IS PDU is split into the wrong number of pieces.

### I11 — the 1 % bandwidth floor is applied per queue instead of to the pool

- **Module:** ip
- **Status:** open, unverified
- **Reference:** `ip_qos_support.ex.c:3826-3840`
- **Ours:** `sim/modules/ip/src/qos.cpp:164`
- **What differs:** The reference floors the pool total; ours floors each queue.
- **Observable:** `total_weight` differs, and with it every queue's WFQ finish time and DWRR
  quantum.

### I12 — Route Table.Size counts default routes that the reference does not

- **Module:** ip
- **Status:** open, unverified
- **Reference:** `ip_cmn_rte_table.ex.c:1102-1265`
- **Ours:** `sim/modules/ip/src/fib.cpp:194-197`, `:237-240`
- **What differs:** The reference counts neither 0/0 routes nor unresolved candidates.
- **Observable:** The statistic is offset by the number of default routes.

### I13 — Total Number of Updates gets samples the reference does not write

- **Module:** ip
- **Status:** open, unverified -- partly recorded
- **Reference:** `ip_cmn_rte_table.ex.c:760-947`, `:3290`, `:5848`
- **Ours:** `sim/modules/ip/src/fib.cpp:130`, `:153`, `:386-404`
- **What differs:** Ours samples on hop addition, owner replacement and backup promotion.
  Promotion also re-enters through `add()` and emits an addition sample.
- **Observable:** `spec-ip-routing-core.md` section 19 already states the reference's behaviour,
  so this is a drift from our own specification.

### I14 — a ping demand with an unknown pattern loses its statistic slot

- **Module:** ip
- **Status:** open, unverified
- **Reference:** `ip_icmp.pr.c:329`, `:423`, `:655`
- **Ours:** `sim/modules/ip/src/icmp.cpp:80-101`
- **What differs:** The reference marks the slot invalid and keeps the row number; ours removes
  the row.
- **Observable:** Every later demand's statistic dimension and `identifier` shift by one.

### I15 — a static route resolved through another route is pinned to that route's first hop

- **Module:** ip
- **Status:** open, unverified
- **Reference:** `ip_cmn_rte_table.ex.c:2360-2403`
- **Ours:** `sim/modules/ip/src/fib.cpp:305-315`
- **What differs:** The reference re-resolves per packet.
- **Observable:** The static route does not follow the underlying route's change.

### I16 — Default Queue is an array index where the reference resolves it by queue number or priority

- **Module:** ip
- **Status:** open, unverified
- **Reference:** `ip_qos_support.ex.c:2196`, `:5106`, `:6449`, `oms_qm.ex.c:1446`
- **Ours:** `sim/modules/ip/src/config.cpp:480`, `src/qos.cpp:177-211`
- **What differs:** The reference resolves the attribute against Queue Number under CQ or Queue
  Priority under PQ and ignores it entirely for WFQ/MWRR/MDRR/DWRR. Under PQ, equal priorities
  break to the highest index there and the lowest here.
- **Observable:** Unclassified traffic goes to a different queue than there whenever the numbering
  is not the ordering.

### I17 — three smaller FIB disagreements

- **Module:** ip
- **Status:** open, unverified
- **Reference:** `ip_cmn_rte_table.ex.c:3996`, `:5579`, `:5685`
- **Ours:** `sim/modules/ip/src/fib.cpp:54`, `:125`, `:138`
- **What differs:** A re-announced hop is de-duplicated here and appended there; directly-
  connected and custom protocols are refused a backup slot there and accepted here; the first
  `Time Between Updates` sample is suppressed here.
- **Observable:** Three separate small divergences in the same file, grouped because each is a
  line.

### I18 — Inter-repetition Time and Start Time are constants where the reference redraws distributions

- **Module:** ip
- **Status:** open, unverified -- possibly in scope of deviation 20.32
- **Reference:** `ip_icmp.pr.c:433`, `:580`, `:732`
- **Ours:** `sim/modules/ip/src/config.cpp:456`, `src/icmp.cpp:221`
- **What differs:** The reference draws from a distribution at run time.
- **Observable:** Session instants differ, and so does the RNG stream after them.

### I19 — load_bps is read and never assigned

- **Module:** ip
- **Status:** open, unverified -- low impact today
- **Reference:** `ip_rte_support.ex.c:4733`, `:4788`
- **Ours:** `sim/modules/ip/include/netlab/ip/iface.hpp:60`, `src/forwarding.cpp:394`
- **What differs:** The field exists and is read in `ip_encap_ind_v4`; nothing writes it.
- **Observable:** Interface load is always 0, and EIGRP's load term with it. Harmless until an
  IGRP module exists.

### I20 — the BGP bit is not forced on for every non-MANET interface

- **Module:** ip
- **Status:** open, unverified -- low impact
- **Reference:** `ip_dispatch.pr.c:4013`
- **Ours:** `sim/modules/ip/src/dispatch.cpp:507`
- **What differs:** The reference comments "Set BGP to always receive the intrpt from IP" and ORs
  the bit unconditionally; ours ORs interface rows only.
- **Observable:** Small in practice, because our BGP self-starts.

### A1 — queue service is strict priority by service category where the reference's default is round robin

- **Module:** atm
- **Status:** open, unverified -- supersedes the premise of open item 31
- **Reference:** `ams_tm_support.ex.c:448`, `:496`, `:719-728`, `ams_qm_support.ex.c:199-250`
- **Ours:** `sim/modules/atm/src/queueing.cpp:156-193`
- **What differs:** The reference's default scheme is round robin across class queues, overridden
  by the port's `Queuing Scheme` attribute; a priority ordering exists only under PQ and is by
  configured Weight, not by service category. Signalling gets its own never-lossy queue there.
- **Observable:** `atm.md` section 7's headline measurement -- that CBR loses nothing under
  congestion -- is a property of our scheduler, not of the reference's default. See V3: the fact
  that justified ours is dead code.

### A2 — the four CLP discard thresholds are nested percentages, and our defaults invert two of them

- **Module:** atm
- **Status:** open, unverified -- second highest impact
- **Reference:** `ams_tm_support.ex.c:1091-1098`, `:1214`
- **Ours:** `sim/modules/atm/src/attributes.cpp:59-93`, `include/netlab/atm/queueing.hpp:34-41`
- **What differs:** Only CLP0PPD is a percentage of the buffer. CLP1EPD is a percentage of
  CLP0PPD, and the remaining two are percentages of bands between them, offset by CLP1EPD. The
  construction guarantees an ordering.
- **Observable:** Our shipped defaults invert it: we discard CLP=0 PDUs before CLP=1 tails, the
  opposite of the intent. Open item 22 records the units but not the nesting.

### A3 — EFCI is marked on arrival, against the wrong quantity, with the wrong comparison

- **Module:** atm
- **Status:** open, unverified
- **Reference:** `ams_atm_sw_v3.pr.c:2505-2528`, `ams_tm_support.ex.c:1845`
- **Ours:** `sim/modules/atm/src/queueing.cpp:129-136`
- **What differs:** The reference marks on departure, against that VC queue's absolute cell count,
  with `>`. Ours marks on arrival, against the port's occupancy fraction, with `>=`.
- **Observable:** `atm.md` section 15 says this "could not be settled from the install at all". It
  is in plain source -- see the correction landed in #117.

### A4 — a single-cell AAL5 PDU is EPD-tested here and never there

- **Module:** atm
- **Status:** open, unverified
- **Reference:** `ams_aal5_conn_v3.pr.c:272-277`, `ams_atm_sw_v3.pr.c:2382`, `:2425`
- **Ours:** `sim/modules/atm/src/queueing.cpp:103-111`
- **What differs:** A cell that is both SOP and EOP is marked EOP in the reference, and the last
  cell of a PDU is always enqueued.
- **Observable:** Every bare TCP ACK over IP-over-ATM is discarded here at the EPD threshold and
  delivered there.

### A5 — VP switching wins over VC switching in the reference; a VC entry wins in our table

- **Module:** atm
- **Status:** open, unverified
- **Reference:** `ams_atm_trans_v3.pr.c:29`, `:431-463`
- **Ours:** `sim/modules/atm/src/conntable.cpp:32-36`
- **What differs:** The reference tries the VP table first. The reserved-VCI case our precedence
  rule exists to serve is handled there by a hard-coded VPI 0 / VCI 5-6 test.
- **Observable:** A cell on a VC that a VP cross-connect also covers takes a different path.
  `atm.md` section 5 records our rule as deliberate; the reason given for it is not the
  reference's.

### A6 — AAL5 hands the whole PDU to the port where the reference paces cells at 1/PCR

- **Module:** atm
- **Status:** open, unverified
- **Reference:** `ams_aal5_conn_v3.pr.c:229-235`, `:706-718`
- **Ours:** `sim/modules/atm/src/proc_uni.cpp:239-245`
- **What differs:** The reference emits one cell every `1/PCR` seconds, in cells per second with a
  floor of 100, carried across PDU boundaries.
- **Observable:** `AAL5 Delay` is systematically smaller here, and our source offers cells back to
  back at line rate rather than at the contract rate -- which is the regime `atm.md` section 6.3
  analyses.

### A7 — there is no switch fabric delay attribute

- **Module:** atm
- **Status:** open, unverified -- a default switch still agrees
- **Reference:** `ams_atm_sw_v3.pr.c:1286-1310`, `:5877`
- **Ours:** `sim/modules/atm/include/netlab/atm/switch.hpp:46-53`
- **What differs:** The reference charges `1/Switching Speed` per cell on top of the lookup delay.
- **Observable:** The default is unspecified, which is 0, so a default switch matches. A
  configured one does not.

### A8 — we police a cell whose connection terminates at this node

- **Module:** atm
- **Status:** open, unverified
- **Reference:** `ams_atm_trans_v3.pr.c:492`, `:1086-1090`
- **Ours:** `sim/modules/atm/src/switch.cpp:95-129`
- **What differs:** The reference runs UPC only on the forwarding path.
- **Observable:** Locally terminating traffic is subject to a GCRA that the reference never
  applies to it.

### A10 — a non-octet SDU is carried there and dropped as oversized here

- **Module:** atm
- **Status:** open, unverified
- **Reference:** `ams_aal5_conn_v3.pr.c:197`
- **Ours:** `sim/modules/atm/src/aal5.cpp:58`, `src/proc_uni.cpp:231`
- **What differs:** The reference divides by 8 and carries on.
- **Observable:** An SDU whose bit length is not a multiple of 8 is refused here.

### A11 — UPC configuration is per connection where the reference's is per node

- **Module:** atm
- **Status:** open, unverified -- reachable either way
- **Reference:** `ams_atm_trans_v3.pr.c:225-258`
- **Ours:** `sim/modules/atm/include/netlab/atm/conntable.hpp:40`
- **What differs:** The reference has one block per node with four entries, one per service
  category, overridable per connection.
- **Observable:** Identical results are reachable, but the per-node default has no counterpart
  here.

### S1 — the reference's ECMP duplicate check never fires for a router next hop

- **Module:** isis
- **Status:** open, unverified -- partly recorded
- **Reference:** `isis_system_support.ex.c` in `isis_system_nh_entries_add`, `:3497-3516`
- **Ours:** `sim/modules/isis/src/system.cpp:224-228`, `:256`
- **What differs:** The reference compares each installed hop against `temp_addr`, filled from the
  *local* interface, while the address it is about to install comes from the neighbour -- so the
  two are never equal and the duplicate is appended. Ours compares the hop it is about to insert
  and skips it.
- **Observable:** An external prefix advertised by two level-2 routers at equal cost through the
  same first hop gets that hop listed twice there, and one IP row per hop means a duplicate FIB
  row -- changing the ECMP path count and any load split over it. `spec-isis.md` section 24 item
  11 records the comparison difference but not this consequence.

### B1 — the withdrawn-prefix list is pruned by us, and the reference's MRAI purge is built around the full list

- **Module:** bgp
- **Status:** open, unverified
- **Reference:** `bgp.pr.c:2567-2676`, `:2929-2934`, `bgp_support.ex.c:1531-1540`
- **Ours:** `sim/modules/bgp/src/speaker_core.cpp:116`, `:124`, `:155`, `src/bgp_proc.cpp:504`
- **What differs:** The reference never removes an element from that list, and says so twice in
  comments: the purge "should happen for all withdrawn routes, even if they did not make it to the
  local RIB (but made it into the MRAI delayed hash for this connection)". Ours keeps only
  prefixes whose Loc-RIB entry existed and belonged to the withdrawing peer.
- **Observable:** For a prefix that was not the Loc-RIB best from that peer, the reference still
  purges that peer's MRAI -- dropping a held advertisement and, where there is no entry, creating
  one -- so the next advertisement is delayed by a full MRAI, 30 s by default. Ours can advertise
  immediately. Where no withdrawn prefix was best, ours skips propagation entirely.

### B2 — a route redistributed before the BGP start time is dropped instead of parked

- **Module:** bgp
- **Status:** open, unverified
- **Reference:** `bgp.pr.c:3909-4070`, `:5885-5893`
- **Ours:** `sim/modules/bgp/src/bgp_proc.cpp:1003-1009`
- **What differs:** The reference keeps an unported-route list, inserting, replacing (by running
  the best-path comparator) or removing entries, and ports them into the Loc-RIB at start, before
  the `network` statements are read. Ours destroys the redistribution info and returns. There is
  no unported list in the module.
- **Observable:** With a redistribution source that reports before `BGP Start Time`, the reference
  advertises those prefixes as soon as the session comes up and ours never does unless IP re-
  notifies. `bgp.md` does not record this.

### B3 — a withdrawn redistributed route is deleted silently, with no replacement and no withdrawal

- **Module:** bgp
- **Status:** open, unverified
- **Reference:** `bgp.pr.c:4194-4262`, `:4370-4372`
- **Ours:** `sim/modules/bgp/src/speaker_core.cpp:288-298`, `src/bgp_proc.cpp:985-1000`
- **What differs:** The reference calls `bgp_replacement_route_find` and, if one is found,
  replaces the Loc-RIB entry, marks the prefix withdrawn, puts the replacement on the new-route
  list and updates IP; with none it deletes and still marks withdrawn. Either way the withdrawal
  is propagated. Ours deletes the row and propagates only when there are new routes, which a
  withdrawal does not produce.
- **Observable:** The prefix stays advertised to every peer after the route is gone -- a black
  hole -- and a good replacement sitting in another peer's Adj-RIB-In is never promoted.

### B4 — we install redistributed routes back into IP and the reference never does on that path

- **Module:** bgp
- **Status:** open, unverified
- **Reference:** `bgp.pr.c:4111-4128`, `:4140-4172`, `:4287-4302`
- **Ours:** `sim/modules/bgp/src/speaker_core.cpp:58-73`, `:328`, `src/bgp_proc.cpp:229-250`
- **What differs:** None of the reference's redistribution branches calls `bgp_update_ip_tables`;
  the comparator-wins branch only *deletes* the old IP entry. The route came from IP, so it is not
  pushed back. Ours always builds an `IpUpdate` and installs.
- **Observable:** With `BgpSetup::use_route_api` on, every redistributed prefix gets an extra FIB
  row owned by BGP with next hop 0.0.0.0 and admin distance 200, competing with the IGP's own
  entry. `bgp.md` records that installation is "written but not exercised end to end"; it does not
  record that this path should not install at all.

