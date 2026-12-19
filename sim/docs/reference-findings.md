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

Three states, and the test enforces that every entry names one of them.

- **VERIFIED** -- both cited sides were read by hand, by the person recording the entry, after the
  reading that produced it.
- **PLAUSIBLE** -- the reference side was read and confirmed, but the conclusion rests on an
  inference the reader states explicitly. Different from unverified: somebody looked, and said
  where the reasoning stops.
- **unverified** -- one reading's claim, not re-read.

Everything that is not VERIFIED is one reading's claim. The distinction is not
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

    open findings: 157

## Settled by a reading, and NOT a finding

Recording these matters as much as the findings: each cost real reading time, and the next person
should not spend it again.

- **The server CPU does not model contention on the standard node models.**
  `ethernet_server_adv.nd.m` promotes `CPU Resource Parameters` with
  `Task Contention Mode = Contention Already Modeled`, and `oms_simple_cpu.pr.c:156` reads the
  multi-tasking table only in the other mode, so the whole `Oms_Resource_Job_Insert` shared-resource
  machinery (`oms_resource_defs.h:105-170`) is inert at the shipped default. Our plain
  `now + service_time` scheduling is right. `spec-udp-apps.md:1077-1079` already said so; it was
  re-checked on 2026-12-18 because it looked like a major finding, and it is not one.
- **`Flows.Throughput (bits/sec)` is dead code in the reference too.**
  `mpls_mgr_link_flow_stat_get` (`mpls_mgr.pr.c:2017-2054`) is the only site that registers it and
  it has **no caller** -- `grep -n 'link_flow_stat_get' mpls_mgr.pr.c` returns its forward
  declaration at `:149` and its definition, nothing else. Our omission is parity, not a gap, and the
  long-standing `mpls.md` open item asking for its sampling rule is answered: there isn't one.
- **RIPv2 authentication is absent on both sides.** Parity, not a gap.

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
- **Status:** closed by #119, VERIFIED
- **Reference:** `ip_qos_support.ex.c:3739-3764`
- **Ours:** `sim/modules/ip/src/qos.cpp:300-312`, `include/netlab/ip/qos.hpp:92`, `src/config.cpp:491`
- **What differs:** The reference converts the configured weight into a rate -- Relative `weight
  *= bw/800`, Absolute `*= 1/8`, Not_Used `= bw/8` -- and then sets `burst = 0.2 * weight` when
  none is configured. Ours treats the weight as a raw byte rate and leaves `burst_size` at 0.
- **Observable:** A bucket of 0 admits nothing, so every LLQ packet is dropped once the interface
  passes the 0.8 congestion threshold. The low-latency queue is the one that must not drop.

### I21 — the LLQ token bucket starts empty where the reference starts it full

- **Module:** ip
- **Status:** closed by #119, VERIFIED
- **Reference:** `oms_qm.ex.c:1401-1409`
- **Ours:** `sim/modules/ip/src/qos.cpp` in `configure()`
- **What differs:** The reference fills the bucket when the queue's scheduler variables are created
  -- `pq_vars->num_tokens = <burst size>`, with `last_update_time = 0.0`. Ours left `tokens` at 0.
- **Observable:** A conforming class had its first packets dropped while the bucket filled, and a
  class whose packets are larger than one refill interval was dropped indefinitely. Found by the
  test written to close I1, not by the reading -- which is the argument for closing a finding with a
  test rather than with an edit.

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
- **Status:** closed 2026-12-19, VERIFIED
- **Reference:** `ams_aal5_conn_v3.pr.c:272-277` -- the comment reads "A cell that is both the EOP
  and SOP is marked as EOP", and the code matches it: the EOP test is first and the SOP arm is an
  `else if (first_cell_flag)`. `ams_atm_sw_v3.pr.c:2382` gates the whole EPD test on
  `if (FIRST_CELL)`; `:2425` is the `else if (LAST_CELL)` arm a single-cell PDU reaches instead,
  which clears `PPD_activated` and returns enqueue "to avoid confusion at the receiver".
- **Ours:** `sim/modules/atm/src/queueing.cpp:103-111`
- **What differs:** A cell that is both SOP and EOP is marked EOP in the reference, and because
  the EPD test is gated on SOP it is never applied to a single-cell PDU at all.
- **Observable:** Every bare TCP ACK over IP-over-ATM was discarded here at the EPD threshold and
  delivered there -- as was every short UDP datagram and every 40-byte segment. Dropping pure
  acknowledgements collapses a sender's window in a way the reference never produces.
- **Closed:** step 3 of `PortQueues::enqueue` gained a `!last` term, and the `end_of_pdu()` call
  inside its `last` arm is gone -- a single-cell PDU now falls through to the normal path, whose
  own `if (last) end_of_pdu();` at the end of the function does the same work.
- **Tests:** the existing CLP case was rewritten to use multi-cell PDUs on three VCs, because as
  written it relied on single-cell PDUs being EPD-tested and so asserted the defect. A new case
  asserts a single-cell PDU is Queued above the threshold while a multi-cell one on the same queue
  is still DroppedEpd. Four assertions fail with the fix reverted.
  `netlab_atm_tests` is 3847 assertions in 106 cases.
- **Deliberately out of scope:** step 5, the genuinely full buffer. The reference's LAST_CELL arm
  does return enqueue from this function, but the port capacity limit it then meets lives in
  `oms_qm`, which this reading did not cover. A separate entry should be opened if it matters.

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

### F1 — the FRAD reads its stream number where the reference dispatches on the packet's format

- **Module:** framerelay
- **Status:** open, VERIFIED
- **Reference:** `frms_frad_mgr_v2.pr.c:2031`, `:2036`, `:2046-2086`, `:405-513`, `:570-603`
- **Ours:** `sim/modules/framerelay/src/access.cpp:233-240`, `:252-262`, `:526`, `:553`; `src/builder.cpp:46`, `:86`
- **What differs:** The reference calls `op_intrpt_strm()` once, only to pass it to `op_pk_get`,
  and then decides what arrived by `op_pk_format`: `FRMSC_FR_FRAME_PKFMT` is a data frame,
  `FRMSC_FR_ADMIN_PKFMT` an administrative one, anything else higher-layer data. The index is
  never compared to a constant. Where an index IS used it is matched against values discovered at
  run time -- `frms_frad_net_strm_info` walks link to transceiver to stream object and reads the
  stream's own `src stream`/`dest stream` attributes. Ours tests `op_intrpt_strm() == 0` for the
  higher layer and `strm - 1` for the port, and the builder bakes in the matching `+1`.
- **Observable:** A FRAD wired the way `fr4_station_adv` is wired -- ports on streams 0..3,
  application on 4 -- delivers every higher-layer packet into `handle_network(3)` and every port-0
  frame into `handle_higher_layer`. **Neither side's constant is the reference's behaviour**, so
  renumbering ours to match that one device would still break any FRAD wired differently. The
  faithful change is to dispatch on the arriving packet's format, which we already name as
  `fmt_name::kFrFrame`, and to resolve the port from a discovered stream-to-port map. This
  supersedes the lead recorded in `node-models.md` section 4a, which proposed renumbering.

### F3 — the FRAD's global Residual Error Rate divides by the wrong total, and disagrees with our own switch

- **Module:** framerelay
- **Status:** closed 2026-12-19, VERIFIED
- **Reference:** `frms_support_v2.ex.c:189`, and its comment at `:180-188`;
  `frms_frad_conn_v2.pr.c:1070` (destroyed, bumped right after `op_pk_destroy`), `:1466` (sent,
  bumped only after the `op_pk_send` a discarded frame never reaches)
- **Ours:** `sim/modules/framerelay/src/access.cpp:381-386`
- **What differs:** The reference computes `1 - ((frames_sent - frames_dest)/frames_sent)`, that
  is destroyed over sent, with a destroyed frame in the numerator and NOT in the denominator. Ours
  divides by `sent + destroyed`. `FrSwitch::write_rer` (`fr_switch.cpp:211-214`) uses the
  reference's formula, so the two halves of our own module disagree with each other.
- **Observable:** The module's own published policing case -- 100 frames, 45 forwarded, 55
  discarded -- gives the reference 55/45 = 1.2222 and gives us 55/100 = 0.55. The reference's
  series is deliberately unbounded above 1 and its comment says so; ours is a fraction of offered
  traffic. `framerelay.md` FR-D3 claims "this module's formula is the same", which is true of the
  switch and false of the FRAD.
- **Closed:** `FrAccess::write_global_rer` now computes `1 - ((sent - destroyed) / sent)` and
  returns early on `rer_sent_ == 0`, which is `FrSwitch::write_rer`'s existing form and the
  reference's. The published policing case now asserts the global series directly: 55 samples,
  the last of them 55/45 = 1.2222, and explicitly **above 1** -- the reference's comment at
  `:180-188` says the series is a lower bound on loss, "assuming that all the frames that are not
  yet delivered will not be destroyed", not a fraction of the offered traffic. With the fix
  reverted the measured value is 0.55, exactly as the Observable above predicted.
  `framerelay.md` FR-D3 now states the formula and records that it was true of one writer only.
  `netlab_framerelay_tests` is 117407 assertions in 92 cases.

### F2 — the switch's discard ladder measures a buffer that still holds the frame on the wire

- **Module:** framerelay
- **Status:** open, unverified
- **Reference:** `frms_switch_v2.pr.m:18` at byte offsets 59019, 62687, 28733
- **Ours:** `sim/modules/framerelay/src/fr_switch.cpp:373`, `:387`, `:254`, `:179-181`
- **What differs:** The reference removes the head frame at the START of its transmission
  (`op_subq_pk_remove(..., OPC_QPOS_HEAD)`) and then schedules the completion, so
  `OPC_QSTAT_BITSIZE` never includes the frame being serialised. Ours peeks with
  `op_subq_pk_access` in `start_service` and removes only in `handle_service_complete`.
- **Observable:** On any backlogged port our occupancy is the reference's plus the head frame's
  bits at every threshold comparison. On the module's own ladder case -- 10000-bit buffer,
  1000-bit frames -- that is a constant 0.1-of-capacity upward bias: we cross both discard
  thresholds one frame early and set DE by network action one frame early.

### F4 — the FRAD polices at transmission start; we police on arrival from the higher layer

- **Module:** framerelay
- **Status:** open, unverified
- **Reference:** `frms_frad_conn_v2.pr.c:819-849`, `:881`, `:959`, `:2641-2688`
- **Ours:** `sim/modules/framerelay/src/access.cpp:358-370`, `:388-410`, `:474`
- **What differs:** The reference encapsulates and only enqueues onto the PVC's own transmit list,
  then tests `currently_transmitting` and runs the conformance test only when the port is free. A
  frame on a busy port waits uncharged and is tested later. Ours charges the policer the moment
  the higher layer hands the packet down.
- **Observable:** Whenever the FRAD's port is backlogged a frame is charged to a different Tc
  interval than there, by exactly its queueing delay -- reordering which frames conform, which are
  DE-tagged and which are discarded, and changing `Bit Usage Counter` per interval. It also moves
  where the loss appears: the reference can hold a frame in the queue and discard it later as non-
  conforming, so it occupies queue space and delays the frames behind it, while ours never lets it
  in.

### F5 — receive-side throughput and utilization count the frame, not the decapsulated packet

- **Module:** framerelay
- **Status:** open, unverified
- **Reference:** `frms_frad_conn_v2.pr.c:2376`, `:1588`, `:1694`, `:1704-1713`; contrast `:1390`, `:1545`
- **Ours:** `sim/modules/framerelay/src/access.cpp:557`, `:593-608`, `:616`
- **What differs:** On receive the reference passes the packet taken out of the `information`
  field, so `pk_size` excludes the 72-bit frame overhead for `Throughput (bits)`, `(bits/sec)`,
  the wave width and `Inbound Utilization`. On send it passes the frame, so Load and `Outbound
  Utilization` DO include it. Ours uses `frame.size_bits()` for both directions.
- **Observable:** Every receive-side bit statistic reads 72 bits per frame high -- 1.73 % on the
  module's own IP-over-FR case, 3.4 % on a 262-octet frame -- and the receive-side square wave is
  72/rate seconds too wide. The same excess reaches the global `Frame Relay.Throughput` series.

### F6 — the switch's falling-edge congestion update runs only when another frame is already queued

- **Module:** framerelay
- **Status:** open, unverified
- **Reference:** `frms_switch_v2.pr.m:18` at byte offsets 62799, 36382-36626, 59019, 64994
- **Ours:** `sim/modules/framerelay/src/fr_switch.cpp:409`, `:293-314`
- **What differs:** `frms_switch_subq_congestion_param_update` has exactly one call site in the
  whole model: inside the `transmit` state's `if (op_subq_empty(...) == OPC_FALSE)` branch, after
  the next frame is removed. It is not called in `tx_proceed` and not on the branch where the
  queue empties and the port goes free. Ours calls it unconditionally at the end of
  `handle_service_complete`.
- **Observable:** Two differences in opposite directions. When a burst drains completely the
  reference never re-evaluates, so the flag stays set over an empty buffer and the next frames get
  FECN/BECN with no congestion; ours clears it immediately. And when the update does run the
  reference sees the occupancy with the next frame already removed, so our falling-edge crossings
  all happen one frame late.

### F7 — Network Congestion Status carries a different quantity, not just a different sample count

- **Module:** framerelay
- **Status:** open, unverified
- **Reference:** `frms_switch_v2.pr.m:18` at byte offsets 35638, 28733, 36626, 40488
- **Ours:** `sim/modules/framerelay/src/fr_switch.cpp:194-207`, `:289`
- **What differs:** Every reference write is the occupancy band of the ONE subqueue being
  evaluated -- true in each congested band, false in the band below `enable_congestion_status`.
  That false branch deliberately leaves the flag that drives FECN/BECN set, so the statistic and
  the flag say different things on purpose. Ours writes the OR of the switch's latched flags, and
  only on change.
- **Observable:** A single-port switch rising to 0.75 of capacity and falling back to 0.6: the
  reference writes 1 then 0 (still above the disable threshold, flag still set, FECN still
  applied); we write 1 then nothing, and our bottom band reports true where the reference reports
  false. FR-D5 records only the sample count and open item 13 only the per-switch scope.

### F8 — the FRAD has one FIFO per port where the reference has one queue per PVC arbitrating for it

- **Module:** framerelay
- **Status:** open, unverified -- structure CONFIRMED, contended grant order PLAUSIBLE
- **Reference:** `frms_frad_conn_v2.pr.c:819-849`, `:881`, `:1076-1115`, `:2641-2688`
- **Ours:** `sim/modules/framerelay/src/access.cpp:474`, `:504-527`
- **What differs:** Each reference connection process owns its own transmit list; the shared port
  carries `currently_transmitting` and a registration list of processes that found it busy. On
  completion the head of that list is granted the port, one frame per grant. Ours inserts into a
  single per-port subqueue and serves strictly in frame arrival order.
- **Observable:** On a FRAD port carrying two or more PVCs with simultaneous backlogs the
  interleaving on the line differs, and so do per-PVC delay and arrival order at the far end.
  Invisible to every test this module builds, because all of them are single-PVC-per-port.
  Distinct from open item 7, which is about the switch.

### F9 — our switch adds every arriving frame to the Residual Error Rate denominator; the reference's never does

- **Module:** framerelay
- **Status:** open, unverified
- **Reference:** `frms_switch_v2.pr.m:18` (three `num_frames_destroyed` sites, no `num_frames_sent`); `frms_frad_conn_v2.pr.c:1466`
- **Ours:** `sim/modules/framerelay/src/fr_switch.cpp:324`
- **What differs:** `num_frames_sent` is incremented in exactly one place in the whole suite,
  `frms_send_frame_to_network` in the FRAD. The switch only ever increments
  `num_frames_destroyed`. Ours does `rer_sent_ += 1` for every frame the switch receives.
- **Observable:** On a three-hop PVC with no loss the reference records one sent per frame and
  ours records four, so any drop ratio we report is diluted by the hop count. FR-D3 covers the
  accumulator being per module but not this extra counting. Because `FrSwitch::write_rer` already
  uses the reference's formula, fixing this alone makes the switch's series correct.

### F10 — FR-D9 stated the reference applies the shaping queue bound unconditionally; it does not

- **Module:** framerelay
- **Status:** closed by #120, VERIFIED
- **Reference:** `frms_frad_conn_v2.pr.c:830`, `:832`, `:846`
- **Ours:** `sim/modules/framerelay/src/access.cpp:358-365`; `sim/docs/framerelay.md` FR-D9
- **What differs:** `frms_higher_layer_frame_enqueue` tests `fr_traffic_shaping ==
  OPC_BOOLINT_ENABLED` and only then compares against `fr_traffic_shaping_queue_size`; the else
  branch inserts unconditionally, so a non-shaping PVC's transmit list is unbounded. OUR CODE
  ALREADY MATCHES. The document was wrong.
- **Observable:** No observable difference except for a shaping PVC configured with queue size 0,
  where the reference's `0 < 0` discards everything and our `> 0` guard means no bound. This also
  settles the open half of open item 14 in our favour: the reference has no FRAD-side transmit
  bound, so our unbounded port subqueue is faithful.
### W1 — the response timeout is one slot time too long and a timeout does not arm the EIFS

- **Module:** wireless
- **Status:** open, unverified
- **Reference:** `wlan_mac.pr.m` extracted x6908, x6981, x1206-1208
- **Ours:** `sim/modules/wireless/src/mac.cpp:1311-1317`, `:1210-1213`, `:454-467`
- **What differs:** The reference's wait-for-response timer is `eifs_time - difs_time` = `SIFS +
  T_ACK(lowest mandatory rate)` = 314 us on 11b, the same for a CTS as for an ACK. Ours is `sifs +
  slot_time + air_time(ACK)` = 334 us. On that timeout the reference also sets `wait_eifs_dur` and
  `nav_duration = now`; ours sets neither -- `wait_eifs_` is assigned only in `note_bad_frame()`.
- **Observable:** Every retry is placed 20 us later here. When an ACK fails after a recent good
  reception the reference defers `rcv_idle + EIFS` (364 us) where we defer `rcv_idle + DIFS` (50
  us). Not in the pure hidden-terminal case, where `rcv_idle_time` is stale on both sides.

### W2 — the twelve traffic-volume statistics are impulses here and rectangles in the reference

- **Module:** wireless
- **Status:** open, unverified
- **Reference:** `wlan_mac.pr.m` extracted x2764-2766, x3005-3007, x4185-4199
- **Ours:** `sim/modules/wireless/src/mac.cpp:769-786`, `:788-805`
- **What differs:** On transmit the reference writes the value now and the zero at `now +
  size/rate`; on receive it writes the value in the PAST at `now - size/rate` and the zero now.
  Ours writes both at the same instant.
- **Observable:** The reference's sample pairs span the frame's air time, so a time-average
  integrates `bits x air_time` where ours integrates zero. Timestamps differ by up to a whole
  frame -- 956 us for a 1023-octet MSDU at 11 Mbit/s. Twelve local statistics.

### W3 — Retransmission Attempts is written per MSDU, never on a drop, and misses the minus one

- **Module:** wireless
- **Status:** open, unverified
- **Reference:** `wlan_mac.pr.m` extracted x5644-5645, x4845-4849
- **Ours:** `sim/modules/wireless/src/mac.cpp:1234-1239`, `:1276-1307`, `:1190-1204`
- **What differs:** Three differences: the reference writes `short + long - 1` when a retry limit
  is reached ("the last retransmission actually didn't happen") and ours writes nothing on a drop;
  the reference writes on every fragment's ACK and ours once per MSDU; our per-fragment path
  resets only the short counter where the reference resets both.
- **Observable:** With `Short Retry Limit` 7 a dropped MSDU contributes a 6.0 sample there and
  nothing here. A four-fragment MSDU yields four samples there and one here. A long-retry count
  surviving across fragments can trip the long limit on a fragment that never failed.

### W4 — the RTS reserves the next fragment as well, which the reference never does

- **Module:** wireless
- **Status:** open, unverified
- **Reference:** `wlan_mac.pr.m` extracted x3065-3066
- **Ours:** `sim/modules/wireless/src/mac.cpp:1327-1331`, called at `:963`
- **What differs:** The reference's RTS duration is exactly `T_CTS + T_ACK + T_data(first
  fragment) + 3*SIFS`, whatever the fragment count. Ours calls `data_duration(more_frag, ...)`,
  which adds another SIFS, the next fragment and another ACK.
- **Observable:** At a 1024-octet threshold and 11 Mbit/s our RTS reserves about 1281 us more, so
  every station hearing it sets its NAV 1.28 ms further out. The determinism suite's RTS/CTS-with-
  fragmentation scenario exercises exactly this.

### W5 — our ACK always carries duration 0; the reference's carries the remainder of the NAV

- **Module:** wireless
- **Status:** open, unverified
- **Reference:** `wlan_mac.pr.m` extracted x2973-2977
- **Ours:** `sim/modules/wireless/src/mac.cpp:911-927`
- **What differs:** The reference derives the ACK's duration from its own NAV, just set from the
  data frame's duration field: `nav - (now + T_ACK)`. For an unfragmented frame that is 0, which
  is what we always send; with `more_frag` it is `2*SIFS + T_ACK + T_next_fragment`.
- **Observable:** During a fragment burst a third station that hears the ACK but not the data
  sender gets no NAV from it here. On 11b at a 1024-octet threshold the reference's ACK carries
  about 1281 us and ours carries 0.

### W6 — the duration field is a double in seconds there and 16-bit whole microseconds here

- **Module:** wireless
- **Status:** open, unverified
- **Reference:** `/home/user/opnet_std/std/include/wlan_support.h:344`, `:365`; `wlan_mac.pr.m` extracted x4489
- **Ours:** `sim/modules/wireless/src/mac.cpp:49-54`, `:1103`, `:1128`, `:505`, `:589`
- **What differs:** The reference declares `double duration;` in both the data and control header
  structures and uses it as a raw time, never quantising or clamping; the 16-bit field size is
  air-time bookkeeping only. Ours rounds up to whole microseconds and clamps at 65535.
- **Observable:** Our own documented case: a CTS for a 2046-octet frame at 11 Mbit/s carries
  2025000000 ps here against 2024363636 ps there. Every reservation is up to 1 us long,
  systematically, and the error accumulates across a burst. The reference also admits durations
  above 65535 us.

### W7 — the tie-break that lets a backoff expiring into a reception win is absent

- **Module:** wireless
- **Status:** open, VERIFIED
- **Reference:** `wlan_mac.pr.m` extracted x6832-6856, x707-713 (the `forced_bk_end` term of BACKOFF_COMPLETED)
- **Ours:** `sim/modules/wireless/src/mac.cpp:874-889`, `:1354-1367`
- **What differs:** The reference cancels the backoff interrupt only `if (op_ev_valid(...) &&
  (backoff_slots > 0.0 || !RECEIVER_BUSY_HIGH))`, and on a zero remainder sets `forced_bk_end`,
  which makes `BACKOFF_COMPLETED` true despite `receiver_busy`. Its comment gives the intent: the
  two events happen at the same instant and their execution order should not change the MAC's
  behaviour. Ours cancels unconditionally and has no such flag -- `grep forced_bk_end
  sim/modules/wireless/` returns nothing.
- **Observable:** When a backoff expires in the same picosecond that a reception begins, the
  reference transmits and we defer. In a saturated BSS that changes the collision count and
  therefore every throughput figure in `wireless.md` section 6.1, which has 0.004 of headroom.

### W8 — Queue Size (packets) counts a different thing

- **Module:** wireless
- **Status:** open, unverified
- **Reference:** `wlan_mac.pr.m` extracted x1666, x1780, x2740-2742, x4865-4867, x5655-5657
- **Ours:** `sim/modules/wireless/src/mac.cpp:434`, `:1014`
- **What differs:** The reference's `total_hlpk_num` counts MSDUs that have arrived and not yet
  completed -- the one in service is still counted, and the statistic is written again when it
  completes. Ours writes the queue size after popping the MSDU into `current_`, and writes nothing
  when it finishes.
- **Observable:** Our Queue Size is exactly one lower for the whole service time of every MSDU,
  and a saturated station reports 0 where the reference reports 1. Our sample set has points only
  at arrival and at service start.

### W9 — the duplicate test ignores the Retry bit and compares the whole sequence-control field

- **Module:** wireless
- **Status:** open, unverified
- **Reference:** `wlan_mac.pr.m` extracted x5069-5070, x4319
- **Ours:** `sim/modules/wireless/src/mac.cpp:603-610`
- **What differs:** The reference declares a duplicate only when the Retry bit is SET, the 12-bit
  sequence number matches, and the stored sequence-control is `>=` the new one. Ours tests the
  whole 16-bit field for equality with no Retry-bit test.
- **Observable:** A re-received earlier fragment of the same MSDU is a duplicate there and not
  here; a frame with the Retry bit clear is never a duplicate there and can be one here.

### W10 — reassembly: the lifetime runs from the wrong fragment, and a mid-burst fragment starts a new MSDU

- **Module:** wireless
- **Status:** open, unverified
- **Reference:** `wlan_mac.pr.m` extracted x5177, x5249, x5209-5214
- **Ours:** `sim/modules/wireless/src/mac.cpp:638-659`
- **What differs:** The reference expires on `now - time_rcvd >= lifetime` with `time_rcvd` reset
  on EVERY inserted fragment; ours measures from the first fragment with a strict `>`. And when no
  entry exists and `frag_num > 0` the reference destroys the fragment; ours creates a fresh entry
  whatever the fragment number.
- **Observable:** A sixteen-fragment burst spread over more than the 0.5 s default is discarded
  here and completed there. After a lost fragment 0 we deliver a corrupt MSDU of the right
  declared size where the reference delivers nothing, and `reassembly_discards()` undercounts.

### W11 — an oversized or zero-length MSDU from the higher layer is accepted here

- **Module:** wireless
- **Status:** open, unverified
- **Reference:** `wlan_mac.pr.m` extracted x1644-1649, x1736-1741
- **Ours:** `sim/modules/wireless/src/mac.cpp:382-420`; `include/netlab/wireless/constants.hpp:21`, `:222`
- **What differs:** The reference refuses an MSDU over 18432 bits unless `Large Packet Processing`
  is enabled, refuses any MSDU whose fragment size would exceed 18432 bits regardless of that
  attribute, and always refuses a zero-length MSDU -- all three counted as `Data Dropped (Buffer
  Overflow)`. Ours applies only the buffer-size test; `kMaxMsduBits` and
  `attr::kLargePacketProcessing` are declared and read by nothing.
- **Observable:** A 3000-octet MSDU is carried here and dropped there with a 24000-bit buffer-
  overflow sample. A zero-bit MSDU is queued and transmitted here.

### W12 — there is an eighth global statistic, Wireless LAN.Network Load (bits/sec)

- **Module:** wireless
- **Status:** open, VERIFIED
- **Reference:** `wlan_mac.pr.m` -- `Oms_Dim_Stat_Reg (my_objid, "Wireless LAN", "Network Load (bits/sec)", stat_info, OPC_STAT_GLOBAL)`, confirmed by `strings`
- **Ours:** `sim/modules/wireless/include/netlab/wireless/constants.hpp:182-188`
- **What differs:** The reference registers a dimensioned global keyed on BSS id and writes the
  MSDU size to it on every enqueue, an AP's relay enqueue included. We declare seven globals and
  not this one. `wireless.md` fact 21 says "the seven globals"; there are eight.
- **Observable:** A per-BSS offered-load series exists there and not here.

### W13 — the control-frame rate for 11a/11g, and the OFDM PLCP padding

- **Module:** wireless
- **Status:** open, unverified -- only reachable with an 11a/11g PHY
- **Reference:** `wlan_mac.pr.m` extracted x1114-1115, x1138-1139, x2402-2457; `wlan_dispatch.pr.m` extracted x1747-1748
- **Ours:** `sim/modules/wireless/src/mac.cpp:180`; `src/constants.cpp:59-82`, `:91-100`
- **What differs:** The reference picks the HIGHEST mandatory rate at or below the configured data
  rate; ours always uses the lowest. And for a non-11b PHY it computes the PLCP per frame -- the
  OFDM branch adds `(SERVICE_AND_TAIL + padding)/rate` on top of a 20 us preamble with `N_dbps =
  rate*4/1e6`; ours uses a fixed overhead and never adds SERVICE+TAIL, leaving
  `kServiceAndTailBits` unused.
- **Observable:** An 11a ACK at a 54 Mbit/s data rate: 24 Mbit/s and about 25.6 us there, 6 Mbit/s
  and 38.67 us here. Every interframe space derived from the control-frame time moves with it,
  EIFS included.

### W14 — rcv_idle_time starts at zero here and at minus two DIFS there

- **Module:** wireless
- **Status:** open, unverified -- narrow
- **Reference:** `wlan_mac.pr.m` extracted x1298
- **Ours:** `sim/modules/wireless/src/mac.cpp:168`
- **What differs:** `rcv_idle_time = -2.0 * difs_time` so the medium is already idle at t = 0.
  Ours initialises it to the current time.
- **Observable:** An MSDU offered in the first DIFS of a run (50 us on 11b) goes straight out
  there and waits here. Same shape as V1.

### W15 — the backoff freeze omits the precision-recovery epsilon

- **Module:** wireless
- **Status:** open, unverified -- marginal
- **Reference:** `wlan_mac.pr.m` extracted x6832, x535 (`PRECISION_RECOVERY 1e-12`)
- **Ours:** `sim/modules/wireless/src/mac.cpp:881-888`
- **What differs:** `ceil((intrpt_time - now - PRECISION_RECOVERY)/slot_time)` against our
  `ceil((target - now)/slot_time)`. `wireless.md` fact 14 states the reference's formula WITH the
  epsilon; our code and section 4.2 omit it.
- **Observable:** Our SimTime is integer picoseconds, so it matters only when the remainder is
  exactly 1 ps: 0 slots there, 1 here, one extra 20 us slot. Effectively unreachable; recorded for
  completeness.

### W16 — the WLAN MAC prunes its own receiver group by frequency overlap

- **Module:** wireless
- **Status:** open, unverified -- our side PLAUSIBLE
- **Reference:** `/home/user/opnet_std/std/wireless_lan/wlan_support.ex.c:634-805`, especially `:726`, `:671-693`
- **Ours:** `sim/modules/wireless/src/pipeline.cpp` RxGroup stage / `PipelineDefaults`
- **What differs:** After channel assignment the reference calls `wlan_rxgroup_reduce` and shrinks
  its transmitter's receiver group to the receivers whose band overlaps, with a roaming exemption,
  skipping it entirely when an `rx_group_config` utility object exists. `wireless.md` fact 3
  records only the `rx_group_config` criteria, which the reference uses INSTEAD of this pruning.
- **Observable:** Two BSSs on non-overlapping 11b channels: the reference's fan-out is one BSS
  wide, ours the whole network. No per-frame difference (ChanMatch suppresses either way) but the
  event count per transmission and the `receptions begun` figure are inflated by the other BSS's
  station count.

### W17 — 802.11g never raises its slot time or CWmin for non-ERP peers

- **Module:** wireless
- **Status:** open, unverified -- unreachable in this module today
- **Reference:** `wlan_mac.pr.m` extracted x1082-1096, x3329, x3340, x4577, x6034-6066, x2311-2330
- **Ours:** `sim/modules/wireless/src/constants.cpp:72-82`
- **What differs:** The reference treats 11g slot time and CWmin as mutable state driven by the
  presence of non-ERP stations -- 9 us / 15 initially, raised to 20 us / 31 with a DIFS and PIFS
  recompute -- and also lowers `operational_speed` to an 11b rate for a non-ERP destination. Ours
  fixes them at construction.
- **Observable:** Only in a mixed 11b/11g BSS, which this module cannot build. Recorded so an 11g
  interop wave does not assume the constants are static.

### T1 — an ECN-marked SYN-ACK makes the reference halve cwnd and drop ssthresh to two MSS at setup

- **Module:** tcp
- **Status:** open, unverified -- highest impact in tcp
- **Reference:** `tcp_conn_v3.pr.c:1224`, `:1240`, `:1830`, `:1843-1861`, `:962`, `:10584`
- **Ours:** `sim/modules/tcp/src/conn.cpp:862`, `:867`, `:1957`
- **What differs:** The reference advances `snd_una` to `iss+1` BEFORE calling
  `tcp_ecn_processing`, and seeds `snd_recover` to `iss`, so the once-per-window test is true on
  the very first segment and the ECE bit that RFC 3168 puts on a SYN-ACK purely as a negotiation
  marker is treated as congestion. Ours processes ECN before the advance, so the test is false.
  Its `tcp_ecn_processing` also has no is-ECN-negotiated guard at all; ours returns early unless
  negotiated.
- **Observable:** `Full-Featured`, MSS 1460: the reference enters ESTABLISHED with `cwnd = 2190`,
  `ssthresh = 2920` and CWR on its first data segment, so it runs congestion avoidance for the
  whole transfer; ours starts at 4380 with `ssthresh = 1073725440` and stays in slow start. On a 1
  Mbit/s 25 ms link that is a transfer that ramps in ten RTTs against one that never ramps.

### T2 — the reference arms a fresh RTT measurement after every retransmission out of the unacknowledged buffer

- **Module:** tcp
- **Status:** open, unverified
- **Reference:** `tcp_conn_v3.pr.c:4767-4780` (outside the `!SACK_RECOVERY` block closing at `:4765`), reached from `:2957`, `:7958`, `:4385`, `:4403`
- **Ours:** `sim/modules/tcp/src/conn.cpp:1982`, `:2070`, `:2192-2229`, `:1462`
- **What differs:** After every resend the reference sets `last_snd_time`, reschedules the RTO and
  arms an RTT measurement at `rtt_seq = snd_nxt` -- the byte PAST the resent segment. Ours arms
  none on a fast retransmit, a New Reno partial-ACK retransmit or a SACK hole retransmit, and for
  go-back-N arms it on the segment's FIRST byte. Ours also leaves `last_snd_time_` untouched on
  those paths.
- **Observable:** After a fast retransmit the reference takes an RTT sample from the
  retransmission itself (Karn does not suppress it, because `rtt_seq` is strictly greater than
  `max_retrans_seq`), so SRTT and RTO move during recovery; ours takes none until the next new-
  data segment. For go-back-N our completion test fires one ACK early, giving a smaller sample.

### T3 — on a New Reno partial ACK the reference kills the RTT measurement before measuring; ours measures first

- **Module:** tcp
- **Status:** open, unverified
- **Reference:** `tcp_conn_v3.pr.c:1376-1382`, `:7939`, `:1386-1390`, `:1477`
- **Ours:** `sim/modules/tcp/src/conn.cpp:926-931`
- **What differs:** Reference order on an ACK that advances SND.UNA: acked bytes, then New Reno
  retransmit (which clears `rtt_active`), then the RTT update, which is then a no-op. Ours updates
  the RTT before the retransmit.
- **Observable:** One extra `Segment Round Trip Time` sample per lost segment in a New Reno
  window, and an SRTT/RTO that moves during recovery where the reference's is frozen. Same class
  as recorded issue 15 but a different site and not FIN-only.

### T4 — the "a fast retransmit already happened this event" suppression is set in opposite cases

- **Module:** tcp
- **Status:** open, unverified
- **Reference:** `tcp_conn_v3.pr.c:1003`, `:1936`, `:1946`, `:1952`, `:7917-7978`, `:4367`
- **Ours:** `sim/modules/tcp/src/conn.cpp:894-896`, `:2071`, `:1608`
- **What differs:** The reference sets the flag BEFORE the "New Reno is already in recovery, only
  inflate" test, so that event sends nothing more; ours sets no flag there and runs the whole send
  loop. Conversely `tcp_new_reno_retransmit` leaves the flag false so more may be sent after a
  partial ACK; ours sets it and sends nothing.
- **Observable:** Two mirror-image differences in how many segments leave on one event during
  recovery: ours sends where the reference sends none, and sends none where the reference sends
  more. A different sent-sequence series and a different recovery duration in any multi-loss
  window.

### T5 — Nagle Per-Send is a live test here and a pre-loop snapshot in the reference

- **Module:** tcp
- **Status:** open, unverified -- no shipped preset selects it
- **Reference:** `tcp_conn_v3.pr.c:4371`, `:5287-5290`
- **Ours:** `sim/modules/tcp/src/conn.cpp:1325-1326`
- **What differs:** The reference captures `unacked_data_exist_before_send_started` once per
  event, before the send loop; ours re-evaluates it on every `next_seg_size()`, i.e. after the
  burst's first segment has gone.
- **Observable:** Three small application packets on an idle connection: the reference emits three
  small segments, ours emits one and holds the rest, so Per-Send behaves like Enabled_RFC. Segment
  count and `Send Delay (Nagle's)` differ.

### T6 — PSH is set on every MSS-sized retransmission once the send buffer has drained

- **Module:** tcp
- **Status:** open, unverified
- **Reference:** `tcp_conn_v3.pr.c:2628-2645`
- **Ours:** `sim/modules/tcp/src/conn.cpp:1858`
- **What differs:** The reference sets PSH if the segment is under an MSS, else only when it is
  exactly an MSS AND exactly one MSS is unacknowledged AND the send buffer is empty. Ours sets it
  on `len < mss || unsent_bytes() == 0`.
- **Observable:** In a bulk transfer whose send buffer has drained -- the common file-transfer
  case -- the reference pushes only the last retransmission and we push all of them. Since the
  receiver uses PSH to mark an application-packet boundary, this can change reassembly boundaries.

### T7 — the CWND and RCV-WND send-delay stopwatches are armed on events where nothing was sent

- **Module:** tcp
- **Status:** open, unverified
- **Reference:** `tcp_conn_v3.pr.c:4426`, `:4457-4481`, `:5300`, `:5306-5313`
- **Ours:** `sim/modules/tcp/src/conn.cpp:1651-1683`
- **What differs:** The reference arms them only when the send buffer shrank during the event and
  data is still left. Ours arms on any event that ends with data left, including one in which
  nothing was sent. Our Nagle stopwatch also uses a different condition and writes at the next
  shrink rather than on the branch that blocked.
- **Observable:** `Send Delay (CWND)` and `(RCV-WND)` are systematically larger here, measured
  from the first blocked event instead of the last productive one, and the sample counts differ.

### T8 — the delayed-ACK segment counter is reset by every ACK-bearing segment here

- **Module:** tcp
- **Status:** open, unverified
- **Reference:** `tcp_conn_v3.pr.c:3384-3386`, `:3325`, `:3007`, `:5659`
- **Ours:** `sim/modules/tcp/src/conn.cpp:1435-1438`
- **What differs:** The reference resets the counter only inside the data-bearing branch; a pure
  ACK cancels the delayed-ACK TIMER but leaves the counter. Ours resets it for any segment
  carrying the ACK flag.
- **Observable:** With `Segment/Clock Based` and `Maximum ACK Segments` 2: after one out-of-order
  arrival the reference's counter is 1, so the next in-order segment is acknowledged immediately;
  ours restarts at 0 and delays that ACK to the next 200 ms tick. ACK timing during recovery
  differs by up to one maximum ACK delay.

### T9 — a passive side offers options the client's SYN never carried

- **Module:** tcp
- **Status:** open, unverified
- **Reference:** `tcp_conn_v3.pr.c:3436`, `:3467`, `:3486-3500`, `:6298`, `:9790`, `:9730`
- **Ours:** `sim/modules/tcp/src/conn.cpp:1529-1550`
- **What differs:** The reference rewrites its per-connection option state to DISABLED while
  processing the incoming SYN AND additionally requires `wnd_scale_rcvd` / `sack_permit_rcvd`
  before putting the option on a SYN-ACK -- two independent guards. Ours keys the SYN-ACK's
  options off the configured attribute.
- **Observable:** The SYN-ACK is 4, 4 or 12 bytes larger than the reference's -- 44 against 24 for
  a Full-Featured server answering a Default client -- and advertises options the peer never
  offered. Acceptance test T-01 does not cover the asymmetric case.

### T10 — Retransmission Timeout is written on every measurement in the reference and only on change here

- **Module:** tcp
- **Status:** open, unverified
- **Reference:** `tcp_conn_v3.pr.c:1534-1546`, `:7840-7845`, `:2690`
- **Ours:** `sim/modules/tcp/src/conn.cpp:1919-1922`, `:1717`
- **What differs:** Two of the reference's three write points are unconditional -- every RTT
  measurement, and every time the RTO timer is armed. Ours writes only when the value changed,
  plus the backoff sites.
- **Observable:** At the `tcp-transfer` operating point the server takes sixteen measurements
  whose RTO is clamped to the 1.0 s minimum every time: at least sixteen samples there, one here.
  `count`, `mean` and `sum` disagree on every run; `max`, `min` and `last` agree. Cheap to confirm
  against the existing capture.

### T11 — the congestion-window statistic is written on every duplicate ACK in the reference

- **Module:** tcp
- **Status:** open, unverified
- **Reference:** `tcp_conn_v3.pr.c:1989`
- **Ours:** `sim/modules/tcp/src/conn.cpp:883-905`
- **What differs:** `tcp_cwnd_stat_update()` sits after the if/else-if at the end of
  `tcp_frfr_processing`, so it runs on every call -- duplicates 1 and 2 below threshold, and every
  post-threshold duplicate on Tahoe. Ours writes only inside the branches that change cwnd.
- **Observable:** `Congestion Window Size` gains `threshold - 1` extra samples per loss episode
  there, plus all post-threshold duplicates on Tahoe. Adds to recorded issue 14 with the opposite
  sign and only under loss, which that operating point never produced.

### T12 — Selectively ACKed Data gets a zero sample on every timeout there, SACK or not

- **Module:** tcp
- **Status:** open, unverified
- **Reference:** `tcp_conn_v3.pr.c:2528-2538`, `:7740-7744`, `:6005`
- **Ours:** `sim/modules/tcp/src/conn.cpp:1813-1816`, `:2089`
- **What differs:** The reference's `op_stat_write(sacked_data, 0.0)` sits OUTSIDE the `if
  (SACK_PERMITTED)` that clears the scoreboard, and the handle is registered for every connection
  regardless of SACK. Ours writes only when SACK is active.
- **Observable:** A Reno or Tahoe connection that times out produces one zero sample per timeout
  there and an empty vector here. Because it is a max-value square wave, the presence of the
  series itself is the difference.

### T13 — the urgent pointer carries an absolute sequence number there and an offset here

- **Module:** tcp
- **Status:** open, unverified -- flag boundary PLAUSIBLE
- **Reference:** `tcp_conn_v3.pr.c:3407-3410`, `:3251`, `:4717`
- **Ours:** `sim/modules/tcp/src/conn.cpp:1456`, `:1861`
- **What differs:** The reference writes the raw `snd_up` state variable; ours writes the distance
  from the segment's own sequence number, clipped to the segment. The URG FLAG test also differs
  -- `snd_up_valid && seq_ge(snd_up, snd_nxt)` against our `seq_gt(snd_up_, start)` -- equivalent
  only if our `snd_up_` means "last urgent byte + 1".
- **Observable:** Both models are internally consistent, so delivery is unaffected, but the field
  value in a packet dump or a 1:1 trace differs by SEG.SEQ.

### T14 — the persist timer is not restarted by a window update that leaves the window at zero

- **Module:** tcp
- **Status:** open, unverified
- **Reference:** `tcp_conn_v3.pr.c:1427-1437`, `:1441-1452`
- **Ours:** `sim/modules/tcp/src/conn.cpp:944`, `:946`
- **What differs:** The reference cancels a pending persist timer unconditionally on an accepted
  window update and then re-arms from now if the window is still zero with nothing outstanding.
  Ours cancels only when the window is positive and re-arms only when none is pending.
- **Observable:** A receiver advertising a zero window while still sending data pushes the
  reference's probe out by one persistence timeout per such ACK; ours fires on the original
  schedule. The probe byte appears at a different time in the sent-sequence series.

### T15 — New Reno's partial-window deflation is guarded against unsigned underflow here and not there

- **Module:** tcp
- **Status:** open, unverified -- reachability not demonstrated
- **Reference:** `tcp_conn_v3.pr.c:1712`; `include/tcp_v3.h:174` (`TcpT_Size` is `unsigned int`)
- **Ours:** `sim/modules/tcp/src/conn.cpp:1935`
- **What differs:** `cwnd = cwnd - acked_bytes + snd_mss` on an unsigned type wraps to about 2^32
  if a partial ACK acknowledges more than cwnd. Ours floors at one MSS.
- **Observable:** Every downstream use would behave as an unlimited window for the rest of the
  recovery epoch in the reference. Needs a large cumulative jump inside recovery; the scenario was
  not constructed.
### R1 — the convergence statistics are written per event here and per convergence cycle in the reference

- **Module:** rip, eigrp, ospf
- **Status:** closed 2026-12-18, VERIFIED -- the machinery moved to
  `sim/modules/ip/include/netlab/ip/convergence.hpp`, where the reference keeps it: one package
  every routing protocol registers with. OSPF had implemented its tau-and-cycle semantics correctly
  since its own wave, in its own module, while rip.md and eigrp.md each said the package "has no
  equivalent" -- so the finding was half a missing feature and half two false claims. RIP's four
  sites and EIGRP's two now call `convergence_trigger`, which writes nothing; the idle timer writes
  one Duration sample and a 1-then-0 Activity pair per cycle. RIP's end-of-simulation Duration
  write is gone and EIGRP's Duration series is no longer empty. Regression tests: `acceptance 63`
  and `R1: a later trigger extends the open cycle` in rip, the two corrected cases in eigrp, and
  ospf's existing suite unchanged at 2012 assertions.
  **The network-level pair stays unimplemented, deliberately** -- see the paragraph below.
- **Reference:** `utilities/oms/oms_routing_convergence.ex.c:506-592`, `:391-504`, `:86` (`OmsI_Convergence_Timer = 5.0`), `:190-198`, `:245-290`; caller `rip/rip_v3.pr.c:702`
- **Ours:** `sim/modules/rip/src/rip_v3.cpp:366-379`; `sim/modules/rip/src/rip_io.cpp:53-66`
- **What differs:** `oms_routing_convergence_event_trigger` writes NO statistic sample at all: it
  opens a cycle, arms a call interrupt at `now + tau` (tau = 5.0 s, or the `Routing Activity Idle
  Timer`) and re-arms on each later trigger, never earlier than the pending one. All three
  `op_stat_write_t` calls in the file are inside `_timer_expiry` -- `Duration` at `now - tau -
  start`, `Activity` 1.0 retroactively at `start`, `Activity` 0.0 at `now - tau` -- and every
  trigger is forwarded to a parent object keyed on subnet 0 that runs the same machinery network-
  wide. Ours writes 1.0 then 0.0 at the CURRENT time on each of four trigger sites, writes one
  Duration sample at end of simulation spanning the node's whole activity, and never writes the
  network pair.
- **Observable:** Two disturbances, 100-103 s and 200-204 s, six route changes each. Reference
  `Router Convergence Duration`: two samples, 3.0 at t=103 and 4.0 at t=204. Ours: one sample of
  104.0 at end of simulation. Activity: four samples there, twenty-four here. The network pair
  gets two samples there and none here. **`rip.md` lines 149-156 and `eigrp.md` 251-260 both
  justify the current behaviour with "only the shared helper can produce it" and "has no
  equivalent" -- the helper's 40 KB of source is in this tree, and a faithful implementation of
  its semantics already exists in `sim/modules/ospf/include/netlab/ospf/convergence.hpp` with a
  test.** `op_stat_write_t` and `op_intrpt_schedule_call` are both implemented in
  `sim/modules/process`. One change closes four statistics in each of two modules, and the same
  argument reaches ospf's network pair, bgp and isis.

  **The network-level pair will not be implemented.** The reference forwards every trigger to a
  parent object keyed on subnet 0 that runs the same machinery for the whole network, so one
  object's cycle state is written by every router in every partition. `sim/CONTRACT.md` requires
  results bit-identical across thread counts and partitionings, and a cycle whose start depends on
  which partition triggered first is exactly what that forbids. All four network-level series
  (`RIP.Network Convergence Duration (sec)` and `... Activity`, and EIGRP's two) stay registered so
  the names exist, and unwritten. Recorded as a permanent accepted deviation in rip.md and
  eigrp.md, alongside M25's random CSPF path selection, which the same rule settles the same way.

### R2 — notification-log message limits are per module here and per simulation there

- **Module:** rip
- **Status:** open, unverified
- **Reference:** `rip/rip_notif_log_support.ex.c:60`, `:69-72`, `:94-125`
- **Ours:** `sim/modules/rip/src/rip_v3.cpp:486-489`, `:331-334`, `:336-341`; `sim/modules/process/src/kp.cpp:1122-1126`
- **What differs:** `rip_notification_log_init` runs its body once per simulation behind a
  function-level static, so one handle with a limit of 128 is shared by every RIP module and the
  kernel caps the whole run. Ours creates a handle per module and counts per module; our
  `op_prg_log_handle_create`'s `max_entries` parameter is unnamed and unused.
- **Observable:** Ten routers with fifty route-invalid expiries each: 128 `Protocol/RIP/Timeouts`
  entries in total there and 500 here. Same shape for the 64-entry configuration log in a network
  of more than 64 routers.

### R3 — the unconnected-interface override is applied on the missing-row path, which the reference never does

- **Module:** rip
- **Status:** open, unverified
- **Reference:** `rip/rip_v3.pr.c:3974-4040`, `:4041-4108`, `:4103-4107`
- **Ours:** `sim/modules/rip/src/rip_v3.cpp:812-822`, `:823-836`, `:839-843`
- **What differs:** The `intf_status == Unconnected` test that forces Disabled and clears
  triggered mode sits inside the else that handles an EXISTING row. An interface that took the
  missing-row path keeps Active however IP reports its status. Ours runs the override
  unconditionally. `spec-rip.md:666-669` places it correctly under "Row present"; the
  implementation is what diverges.
- **Observable:** A passive-RIP host has no `RIP Parameters` tree, so every interface takes the
  missing-row path. With IP reporting one interface Unconnected the reference still sends regular
  updates out of it, counted in `RIP.Traffic Sent`; we send zero. Acceptance test 49 exercises
  only the row-present case.

### R4 — a redistributed route's metric is clamped to 16 here and stored raw there

- **Module:** rip
- **Status:** open, unverified
- **Reference:** `rip/rip_v3.pr.c:3163`, `:5137-5146`; the only clamp is `rip/rip_support.ex.c:57-61`, for a route-map `set metric`
- **Ours:** `sim/modules/rip/src/rip_io.cpp:517`
- **What differs:** The reference stores whatever the redistribution row said, unbounded;
  `RIPC_MAX_METRIC` applies only when a route map rewrites the metric. We clamp every
  redistributed candidate to 16.
- **Observable:** With `Metric = 20` the reference holds the prefix at 20 and advertises 20. That
  also changes its CLASSIFICATION: `rip_rte_entry_is_redistributed` requires `metric < infinity`,
  so at 20 the entry is not redistributed, a later withdrawal takes the internal-route arm and the
  prefix is never poisoned. At 16 ours is still redistributed and the withdrawal poisons it.

### R5 — the redistribution-metric sentinels -2, -3 and -7 are not interpreted

- **Module:** rip
- **Status:** open, unverified -- low impact
- **Reference:** `rip/rip_v3.pr.c:3167-3168`, `:3249-3250`, `:3330-3331`, `:3197`; `include/ip_rte_support.h:581-586`
- **Ours:** `sim/modules/rip/src/rip_io.cpp:506-520`
- **What differs:** The reference replaces a stored metric of -2 or -3 with the IP route's OWN
  metric at redistribution time and rejects -7 outright. Ours treats every negative as "not
  configured" and falls back to `Default Metric`.
- **Observable:** A row configured with `Metric = -2` redistributes at the source protocol's
  metric there and not at all here. The main route into those values is the vendor matrix `rip.md`
  already records as empty here, so in practice only a hand-configured -2 or -3 reaches it.

### E1 — updated summary entries are advertised on the failure paths; the reference throws them away

- **Module:** eigrp
- **Status:** open, VERIFIED on the reference side; **our observable is NOT reproduced** -- see
  "Reachability" below. Do not close this by matching the reference until that is settled.
- **Reference:** `eigrp_as.pr.c:1416` + the free at `:1436`; `:1515` + the free at `:1553`;
  `:5553` and `:5594`, the wrapper's own "It needs to be advertised to the neighbors", and the
  header block at `:5510`; `:415`, the dead `list_size = op_prg_list_size (updated_routes_lptr)`
  taken under "Record the number of updated routes (without summary routes)" and never read
  again; `:6705`/`:6739`, where `summary_lptr` is passed to `eigrp_down_route_process` and freed.
  Machine-checked: `eigrp_summary_update` has exactly **four** call sites -- `:418`
  (`eigrp_as_reply_process`), `:727` (`eigrp_as_query_process`), `:1416`
  (`eigrp_as_neighbor_down_process`), `:1515` (`eigrp_as_link_fail_rec`).
- **Ours:** `sim/modules/eigrp/src/engine_fail.cpp:109-111`;
  `sim/modules/eigrp/src/engine_core.cpp:489-490`;
  `sim/modules/eigrp/src/engine_msg.cpp:420-421`;
  `sim/modules/eigrp/src/engine_redist.cpp:82`
- **What differs:** `eigrp_summary_update` appends every summary index it touches to its first
  argument. The query and reply handlers pass `updated_routes_lptr`, so there the summaries do go
  out; the two failure handlers pass a separate list and then free it without it ever reaching the
  send. The redistribution handler discards it a third time. Ours merges it into `updated` on both
  failure paths.
- **Observable:** With `Auto Summary` on (the default) a hold-timer expiry or a link failure emits
  extra route TLVs here -- 224 bits per affected summary per neighbour -- and downstream routers
  see the aggregate's new metric immediately instead of at the next query or reply. `spec-
  eigrp.md:2060-2062` claims the merge happens for all callers and marks it VERIFIED; that is true
  of the query and reply callers only. **That paragraph was corrected on 2026-12-19**, so this
  sentence now records what it used to say rather than what it says.
- **The reference is wrong here, and we are right.** The wrapper exists to make summaries
  advertised -- it says so three times in its own comments -- and two of its four callers defeat
  that by handing it a scratch list. There is no comment at either failure site justifying the
  hold-back; `:1415` and `:1514` both read only "Update summary entries with updated and deleted
  destinations". The entry is still mutated, so local state stays right; only the TLV is lost,
  and since summaries are refreshed by no periodic update in this model a downstream router keeps
  the stale aggregate metric until the next query or reply happens to touch a component. This is
  the same defect class as deviation 19.36. So this belongs with O6: closing it is a decision with
  reasoning, not a match-the-reference edit.
- **Reachability: our side's observable was looked for on 2026-12-19 and NOT found.** The merge
  was removed from both failure paths and the whole eigrp suite still passed unchanged -- 2448
  assertions in 112 cases outside `[summary]`, no difference. Three attempts to build a scenario
  where the failure-path merge changes what is sent all produced zero messages, because
  `summary_update` READS its first argument (`engine_summary.cpp:289`, `const Indices snapshot =
  updated;`) as the list of changed destinations to walk, so handing it an empty scratch list
  leaves only its `deleted` loop to append anything. A fix, a switch and a test were written and
  then **withdrawn**, because shipping a behaviour switch whose effect cannot be demonstrated is
  the defect this register exists to prevent. What is needed next is a scenario, not a patch.
- **Also established, and not previously recorded:** `engine_msg.cpp:420-421` is in
  `rtp_retransmit` and has **no reference counterpart at all** -- the reference has no RTP
  (deviation 19.22; `retrans`, `rtp`, `Acknowl` and `Sequence Number` return zero hits across
  every `.c` file of its eigrp tree), so retransmission exhaustion never declares a neighbour down
  there. That site must not be put behind any reference-reproduction switch. A comment now says so
  in the code.

### E2 — K1 to K5 are integers in the reference and doubles here

- **Module:** eigrp
- **Status:** open, unverified
- **Reference:** `include/eigrp.h:604`, `:607`, `:610`, `:613`, `:616`; the fold at `eigrp.pr.c:687-691`
- **Ours:** `sim/modules/eigrp/include/netlab/eigrp/metric.hpp:19-23`; `src/metric.cpp:13-18`; `src/attributes.cpp:579-583`, `:392-396`
- **What differs:** The reference stores each K as `int`, so the attribute read truncates and the
  fold `K - 256*floor((double)(K/256))` does C integer division inside the cast. Ours keeps
  doubles and folds in floating point.
- **Observable:** `K1 = 1.5`: the reference computes with 1 and we with 1.5, so every composite
  metric here is 50 % larger and every comparison, variance decision and advertised distance
  differs. `K3 = -1`: the reference keeps -1 and we fold it to 255, flipping the sign and
  magnitude of the delay term.

### E3 — a configured Hold Time of 0 becomes three hello periods there and stays 0 here

- **Module:** eigrp
- **Status:** closed 2026-12-19, VERIFIED
- **Reference:** `eigrp.pr.c:1392-1395` (the -1 fold inside `eigrp_intf_info_read`), `:1557-1559`
  (the second fold in the caller), `:1407-1413` (the `hello >= hold` warning, which precedes it)
- **Ours:** `sim/modules/eigrp/src/config.cpp:99-103`; `include/netlab/eigrp/constants.hpp:163-164`
- **What differs:** The reference defends against two encodings of "3 Hello Times": -1 inside
  `eigrp_intf_info_read`, and a second fix-up in the caller, `if (hold_time == 0.0) hold_time =
  hello_period * 3;`, commented as the symbol-map entry. We implement only the -1 sentinel, so a
  row carrying 0 passes through.
- **Observable:** With `Hold Time = 0` the reference gives that interface 15 s and a stable
  adjacency; we left it at 0.
- **Closed:** The second fold now runs in `AsEngine::interfaces_init`, after `resolve_iface`
  returns. The position matters: the reference writes its `hello >= hold` log entry at `:1407-1413`
  against the UNFIXED value and only then folds at `:1557-1559`, so folding inside `resolve_iface`
  -- which is where our warning is written, `config.cpp:124-126` -- would have suppressed an entry
  the reference writes. The new test asserts the entry is still there, which is what pins it.

  **The Observable above was wrong about where the damage lands, and the test records the measured
  truth instead.** A neighbour record carries the hold time the NEIGHBOUR advertised
  (`tables.hpp:39`), so this router's own adjacencies survive a local 0; what the 0 corrupts is the
  value it puts in the Parameters TLV of every Hello it sends, and the PEER arms its hold timer
  from that. With the fix reverted, the peer ends a 60 s two-router run holding **zero**
  neighbours while this router still holds one. Two assertions fail before the fix and all seven
  pass after; `netlab_eigrp_tests` is 2563 assertions in 129 cases.
  The register's `constants.hpp:181` was `trace::failure_recovery`; the constants are at `:163-164`.

### E4 — an empty AS(es) list excludes the interface in the reference and includes it here

- **Module:** eigrp
- **Status:** open, PLAUSIBLE -- cheapest check on the list, verify first
- **Reference:** `eigrp_support.ex.c:383-417`, gating `eigrp.pr.c:1514-1516`
- **Ours:** `sim/modules/eigrp/src/engine_core.cpp:106-109`; `src/attributes.cpp:617`
- **What differs:** `eigrp_intf_as_is_supported` decomposes the `AS(es)` string on commas and
  returns true only if the id literally appears, falling through to false otherwise -- the empty
  list included. When false with a row present the whole block is skipped: no interface read, no
  multicast registration, no interface init, so the interface has no connected destination at all.
  We treat an empty list as "every AS" and even on a failed test still resolve the row. What was
  NOT read is `op_prg_str_decomp`'s behaviour on an empty string; either plausible result yields
  false for a non-zero AS, so the conclusion follows one inference deep.
- **Observable:** Our own declared default for the attribute is the empty string, so any interface
  row written without an explicit `ases` runs EIGRP here and is invisible to EIGRP there -- no
  Hello, no connected network advertised, the prefix never reaching any peer. A different route
  count on every router.

### E5 — DUAL is completed when a failure-triggered query reaches nobody; the reference leaves it active

- **Module:** eigrp
- **Status:** open, unverified -- reachability PLAUSIBLE
- **Reference:** `eigrp_as.pr.c:4747-4766`, against its twin at `:684-694` which does have the zero test
- **Ours:** `sim/modules/eigrp/src/engine_msg.cpp:186-187`
- **What differs:** We add `if (q == 0) dual_computation_complete(...)` on the failure-triggered
  path. The reference has that check only in `eigrp_as_query_process`, and there is no SIA timer
  to rescue it (deviation 19.10).
- **Observable:** A destination driven active by a failure that finds no neighbour to query stays
  active for the rest of the run there -- no reply can arrive, the stale route stays in the FIB,
  nothing is advertised. Here it resolves at once. But `eigrp_down_route_process` sends the only-
  neighbour case straight to completion via its own branch, which may make a zero count
  unreachable there; worth a test before acting.

### E6 — the updated-destination list is not re-sorted after a link failure

- **Module:** eigrp
- **Status:** open, unverified -- low impact
- **Reference:** `eigrp_as.pr.c:4230`
- **Ours:** `sim/modules/eigrp/src/engine_fail.cpp:106-107`
- **What differs:** The reference sorts the updated list into ascending topology-table index order
  as the last statement of `eigrp_down_link_process`. We stop after excluding active destinations.
  The order matters because the connected network's destination is appended after the per-
  neighbour walk and lands at the tail.
- **Observable:** The route TLVs in the triggered Update after a link failure come out in a
  different order -- connected network last here, in address order there. Same packet count and
  size. Complicated by deviation 19.33: we key on stable ids, not indices, so "sorted by index" is
  not directly expressible.

### E7 — the known-route scan takes the last matching next hop, not the first

- **Module:** eigrp
- **Status:** open, PLAUSIBLE
- **Reference:** `eigrp_as.pr.c:1028-1044` (guarded by `new_route == OPC_TRUE`, so it stops at the first match), `:573-592` (explicit break)
- **Ours:** `sim/modules/eigrp/src/engine_dual.cpp:428-431`, `:539-542`
- **What differs:** Both of our loops assign the index on every match with no break, so they end
  at the LAST match.
- **Observable:** Only when one destination holds two routes with the same successor address. That
  is creatable: the active-state old-successor insert adds a second route with route 0's next hop,
  and `eigrp_reply_process` stores a Reply from the same neighbour with no duplicate check. With a
  duplicate present the two implementations update different route records, so a different cost
  lands at a different position and the successor can change. Both cited sides read; the
  reachability is an inference.

### E8 — the redistribution path defeats deviation 19.36's switch two lines after honouring it

- **Module:** eigrp
- **Status:** open, VERIFIED by reading both sides; **no test covers it**, see Observable
- **Reference:** `eigrp_as.pr.c:6660-6666`, `:6781-6787`, `:6827-6833` -- the redistribution
  handler merges `eigrp_summary_dest_update`'s result directly and **never calls**
  `eigrp_summary_update`. Machine-checked: that wrapper has exactly four call sites and none is in
  `eigrp_as_redistribute`.
- **Ours:** `sim/modules/eigrp/src/engine_redist.cpp:162`, `:166`;
  `sim/modules/eigrp/src/engine_summary.cpp:289-298`
- **What differs:** `engine_redist.cpp:162` passes `!dev_.opnet_summary_replace_no_upward` to
  `summary_dest_update`, which is exactly right for deviation 19.36. Four lines later `:166` calls
  `summary_update(updated, deleted)`, which walks its first argument -- and `:159` has already put
  the redistributed destination's id into `updated` -- and recomputes it through
  `summary_dest_update(*index, false, true)` with `follow_upward` hard-coded `true`
  (`engine_summary.cpp:297`). So the summary re-selects upward anyway and the switch does nothing
  on this path. The hard-coded `true` in the wrapper is itself deliberate and tested
  (`test_summary.cpp:439`, "the summary_update wrapper re-selects upward even for the reference");
  the defect is that the redistribution path goes through the wrapper at all, which the reference
  does not.
- **Observable:** with `opnet_summary_replace_no_upward` set, a redistributed component that
  becomes more expensive should leave the aggregate advertising its stale metric, as the reference
  does. Ours re-selects. **Not demonstrated by a test, and that is the open work here**: forcing
  the flag on as the default and running the whole eigrp suite produces exactly one failure, the
  19.36 case that asserts the default behaviour, so nothing in the suite exercises redistribution
  together with a summary and an upward re-selection. Measured 2026-12-19.

### G1 — the per-interface Multicast Traffic Sent statistics count only PIM control messages

- **Module:** multicast
- **Status:** closed 2026-12-18, VERIFIED -- was the highest impact in multicast
- **Reference:** `ip/ip_pim_sm.pr.c:3226-3247`, `:3244`, `:3246`, `:3176`, `:4444`
- **Ours:** `sim/modules/multicast/src/pim.cpp`, `send_pkt` and `mcast_pkt_forward`
- **What differs:** `ip_pim_sm_ip_process_invoke` is the single funnel for every packet PIM-SM
  hands to IP, and writes the two per-interface sent statistics whenever `interface_to_send !=
  -1`. Control messages reach it from `send_pkt`; forwarded multicast data copies reach the SAME
  funnel from `mcast_pkt_forward`. Ours writes only inside `send_pkt`; `mcast_pkt_forward` calls
  `child_send_dgram` directly, which writes nothing. The reference also has no `pim_sm_status`
  test on that gate, where ours requires `pim_enabled(out_intf)`.
- **Observable:** In any scenario with multicast data the two sent series carry only control
  traffic -- roughly 0.05 pps and 5 bps per interface -- instead of the forwarded data rate. For a
  100 pkt/s, 8192-bit stream on one outgoing interface we report about 0.05 pps and 5 bps where
  the reference reports about 100 pps and 835 kbps. The received series is correct on both sides.
- **Closed:** both paths now go through one `write_intf_sent`, which is this module's answer to the
  reference's single funnel. Its only test is `out_intf >= 0` plus a bounds check, which matches
  `:3244`'s lone `if (interface_to_send != -1)` -- the `pim_enabled` test ours used to apply here
  is gone. That asymmetry is the reference's own: the RECEIVED side at `:3959` DOES gate on
  `pim_sm_status`, and we keep our matching gate there. The negative `out_intf` test covers every
  sentinel at once -- `kUnicastSend` (-1, the register path, which `:3246`'s comment calls out by
  name), `kLocalGroupIface` (-5, which the forward loop already skipped, matching `:4432`) and
  `kIfaceUndef` (-50). Measured on the new case: 17 forwarded copies produced 0 per-interface
  samples before, and at least one each after.

### G2 — we cancel the displaced DR's pending timeout; the reference leaves it pending

- **Module:** multicast
- **Status:** open, unverified -- downstream effect PLAUSIBLE
- **Reference:** `ip/ip_pim_sm.pr.c:6734-6736`; the only cancels are `:2540`, `:8635`, `:8868`
- **Ours:** `sim/modules/multicast/src/pim.cpp:181-187`; `src/pim_nbr.cpp:139`
- **What differs:** `perform_dr_election` assigns the timeout handle with no preceding cancel. Our
  `schedule_dr_timeout` cancels any pending one first.
- **Observable:** When a higher-addressed neighbour displaces the DR the reference keeps the old
  timeout queued; it fires at the old holdtime, momentarily sets `dr_address` to self, re-elects
  the live neighbour and schedules another duplicate -- compounding one per DR change, each also
  running the lazy neighbour sweep early. The elected DR does not differ, because it is always the
  highest address. The sweep timing can change a stale record's lifetime, which decides whether a
  later Hello is a refresh or a new neighbour.

### G3 — our log handles are per node; the reference's are image-wide, so the 25-entry cap is network-wide

- **Module:** multicast
- **Status:** open, unverified
- **Reference:** `ip/ip_notif_log_support.ex.c:5934-5969`; `ip/ip_igmp_rte_intf.pr.c:38`, `:819-835`
- **Ours:** `sim/modules/multicast/include/netlab/multicast/node.hpp:274-292`, `:310`
- **What differs:** `ip_pim_sm_sim_log_handles_init` is guarded by a file-static boolean, so the
  six PIM-SM handles are created once per simulation image, each with a 25-entry limit; the same
  shape for IGMP's two. Our `McastLog` is a member of `McastNode`.
- **Observable:** In a twenty-router topology where every router logs the same warning the
  reference's log holds twenty entries of that kind and then stops; ours holds up to 500. Any test
  that counts log entries across more than one router diverges.

### G4 — the no-RP-for-this-group warning goes to the wrong handle and has the wrong shape

- **Module:** multicast
- **Status:** open, unverified -- generalisation PLAUSIBLE
- **Reference:** `ip/ip_notif_log_support.ex.c:5639-5681`, `:5685-5760`, `:5705-5706`, `:5787`
- **Ours:** `sim/modules/multicast/src/pim.cpp:504-512`
- **What differs:** The reference inserts into a network-wide string hash keyed on "group address,
  node name", so each pair is recorded once with no count, and at end of simulation emits ONE
  entry -- to the Configuration / `Model_Configuration_Error` handle -- holding a node/group table
  capped at 250 pairs. Ours accumulates per node and emits one entry per node per group, with a
  count, on the Protocol / `Model_Internals_Warning` handle; `LogKind::PimConfigError` already
  exists in our enum.
- **Observable:** Three routers each lacking an RP for one group: one configuration-error entry
  listing three rows there, three internal-warning entries here. `spec-ip-multicast.md:3680`
  records that the warning is accumulated and written at end of simulation, but not the handle or
  the network-wide, deduplicated, 250-capped shape. The same mechanism serves three other
  accumulated warnings that were not individually checked.

### G5 — static Membership Groups when no Interface Information row matches the IGMP interface name

- **Module:** multicast
- **Status:** open, PLAUSIBLE
- **Reference:** `ip/ip_igmp_support.ex.c:287`
- **Ours:** `sim/modules/multicast/src/igmp_attrs.cpp:63-67`
- **What differs:** The reference reads `Membership Groups` from an Objid that, after the name-
  matching loop, holds the LAST row visited when nothing matched -- and is uninitialised when
  there are no rows; a subinterface match breaks only the inner loop, so later outer iterations
  overwrite it again. Ours takes the groups from the matching subinterface, else the matching row,
  else leaves them empty.
- **Observable:** Per leaked group the reference sends one notify to PIM-SM with `intf_num = -5`,
  creating a (*,G) entry with a local oif and infinite holdtime plus a Join towards the RP. We
  create none -- a (*,G) row and one Join per leaked group. The reference side is read; what the
  attribute machinery yields for a stale Objid is an inference, and open item 5 in `multicast.md`
  covers subinterfaces generally.
### N1 — the lognormal conversion is the wrong transform entirely

- **Module:** rng
- **Status:** closed 2026-12-18, VERIFIED -- `op_dist_load` converts the outcome's moments into the
  underlying normal's parameters, as `oms_dist_support.ex.c:1087-1103` does, including the
  zero-mean special case. The regression test is in `sim/modules/process/tests/test_kp.cpp`, and it
  asserts on `mean()` and `variance()`, which `rng` computes for the OUTCOME, so it checks the
  thing the reference's arguments name rather than restating the conversion; it also draws 50k
  samples and checks the sample mean, which covers the whole path. Measured at 4M draws in an
  optimised build: `lognormal(1, 1)` samples a mean of 1.00041 and a variance of 1.0014.
  `cli.md`'s wrong restatement of the convention, which is what the KP had implemented, is
  corrected in place.
- **Reference:** `utilities/oms/oms_dist_support.ex.c:1094-1104`; use site `oms_bkg_util.ex.c:447-449`; `base/dist_source.pr.m:9` names it `lognormal (mean, variance)`
- **Ours:** `sim/modules/process/src/kp.cpp:1655-1658`
- **What differs:** OPNET's two arguments are the mean and variance OF THE OUTCOME. The reference
  converts them -- `normal_variance = log(1 + v/m^2)`, `sdev = sqrt(normal_variance)`,
  `normal_mean = log(m) - normal_variance/2` -- and then draws `exp(normal(...))`.
  `oms_bkg_util.ex.c` passes `(mean, stddev*stddev)` of the outcome, which proves the convention.
  Ours passes `{a, sqrt(b)}` straight through, treating the pair as the moments of `ln X` and
  applying neither term.
- **Observable:** `lognormal(1, 1)`: outcome mean 1 there, 4.48169 here -- **4.48x**.
  `lognormal(0.01, 0.0001)`: 0.01 there, 1.0101 here -- **101x**. Any attribute given as a
  lognormal is wrong by orders of magnitude. `cli/src/builtins.cpp:122-123` documents the right
  convention while `cli.md:232` restates it wrongly, and the KP implements the document's version
  -- a fourth instance of our own records being the error.

### N2 — the Box-Muller angle constant is a truncated two pi in the reference

- **Module:** rng
- **Status:** open, unverified -- sets the achievable agreement bar
- **Reference:** `oms_dist_support.ex.c:1148`
- **Ours:** `sim/modules/rng/src/distributions.cpp:19`
- **What differs:** `cos (6.2831852 * u2)` against our `cos(2 * pi * u2)`. Absolute difference
  1.072e-7, relative 1.7e-8.
- **Observable:** Every normal -- and so every lognormal, and the gamma sampler that calls normal
  -- differs from the reference in about the eighth significant digit even with an identical
  uniform stream. **Bit-exact agreement with the reference on any normal-derived number is
  unattainable; the achievable bar is about 1e-7 relative.** That is a fact for `CONTRACT.md`, not
  only a defect.

### N3 — the two Box-Muller uniforms come from different half-open intervals and a different draw count

- **Module:** rng
- **Status:** open, unverified
- **Reference:** `oms_dist_support.ex.c:1142-1143`
- **Ours:** `sim/modules/rng/src/distributions.cpp:17-18`
- **What differs:** The reference rejects an exact zero on BOTH uniforms with a `while` loop, so
  each lands in (0,1] and the draw count per normal is variable. Ours draws `uniform_open()` then
  `uniform01()` -- fixed at two draws, with `u1` shifted up one ulp and `u2` able to be exactly 0.
  The ORDER agrees (radius then angle) and the sacrificed-sine choice agrees.
- **Observable:** No practical difference in the variate, but a long run's stream position cannot
  be aligned with the reference's by counting draws. Our fixed count is the determinism property
  `rng.md` deliberately chose.

### N4 — the positive-outcome loop kills the run in the reference and returns a bad value here

- **Module:** rng
- **Status:** open, unverified
- **Reference:** `oms_dist_support.ex.c:735-750`, `:767-782`, `:44-45`, `:716-717`, `:1280-1333`
- **Ours:** `sim/modules/apps/src/dist.cpp:98-126`
- **What differs:** On exhaustion the reference writes a Results-category log entry and calls
  `op_sim_end`; ours emits a warning and returns the last INVALID outcome, which then flows into a
  schedule time or a packet size. The reference also has an off-by-one: a valid outcome drawn on
  the 1024th try still terminates the run, because the `num_tries == max_count` test follows the
  loop.
- **Observable:** A distribution that almost never yields a positive value ends the reference run
  at the first exhaustion; here it keeps running with a negative size or time. And a distribution
  whose 1024th draw is the first positive one aborts there and succeeds here.

### N5 — traffic scaling multiplies the outcome here and the first argument in the reference

- **Module:** rng
- **Status:** open, unverified
- **Reference:** `oms_dist_support.ex.c:339-358`; call sites `gna_email_mgr.pr.c:185-186`, `gna_video_calling_mgr.pr.c:828`, `gna_database_mgr.pr.c:774`, `gna_rlogin_mgr.pr.c:660`
- **Ours:** `sim/modules/apps/src/dist.cpp:77-82`; `sim/modules/apps/src/http.cpp:251-252`; `sim/modules/apps/src/media.cpp:545-546`
- **What differs:** The reference scales arg0 and reloads the distribution, special-casing
  `uniform`/`uniform_int` to scale arg1 too. For constant, exponential, poisson, pareto and gamma
  that is identical to scaling the outcome. It parts for every other two-argument form:
  `normal(mean, variance)` scales the mean and leaves the variance, so the sd is unscaled;
  `triangular(min, max)` scales only `min`; `weibull(shape, scale)` scales the SHAPE, changing the
  distribution's form.
- **Observable:** Scaling factor 2 with `normal(1, 0.25)`: the reference draws N(mean 0.5, sd 0.5)
  and we draw N(mean 0.5, sd 0.25) -- same mean, half the spread, so burstiness and every queueing
  figure downstream differ. With `weibull(2, 1)` the reference's mean RISES while we halve every
  outcome.

### N6 — one distribution handle is shared by every caller asking for the same parameters

- **Module:** rng
- **Status:** open, PLAUSIBLE -- the stream consequence is kernel-dependent
- **Reference:** `oms_dist_support.ex.c:510-548`, `:543`, `:844-870`
- **Ours:** `sim/modules/process/src/kp.cpp:1636-1692`, `:1717-1722`, `:1735`
- **What differs:** `known_dist_handle_mapping` is process-global: a second `oms_dist_load` with
  the same name and arguments finds the existing handle, increments `num_references` and returns
  the SAME `Distribution*`; `oms_dist_destroy` unloads only at zero. Ours builds an independent
  value each time, samples the CALLING PROCESS's stream, and `op_dist_unload` is a no-op with no
  refcount.
- **Observable:** If the kernel attaches a stream to the `Distribution` object -- the natural
  reading of `op_dist_outcome(Distribution*)` -- then every node configured with
  `exponential(1.0)` interleaves draws from ONE stream there, so their interarrivals are
  correlated by event order and change with the partitioning; here each process is independent by
  construction. The largest structural difference in how stochastic traffic is generated, and
  exactly the property `rng.md` chose. The kernel is not in `std/`, so the stream half cannot be
  confirmed.

### N7 — an unloadable distribution string is fatal there and silently absent here

- **Module:** rng
- **Status:** open, unverified
- **Reference:** `oms_dist_support.ex.c:239-246`, `:600-612`, `:215-222`
- **Ours:** `sim/modules/apps/src/dist.cpp:51-56`
- **What differs:** A nil handle ends the run with a named message. An unknown NAME instead falls
  back to `constant(arg0)` with a message and the run continues. A literal placeholder like "mean"
  is rejected and fatal. Ours sets `DistSymbol::Absent`, which callers read as "this attribute has
  no distribution".
- **Observable:** A typo aborts the reference run; here it silently disables the traffic source
  and the run completes with zero load. `gauss(0,1)` becomes `constant(0)` there and absent here.

### N8 — the reference's own Erlang moment helpers contradict its own argument names

- **Module:** rng
- **Status:** open, PLAUSIBLE
- **Reference:** `base/dist_source.pr.m:9` says `erlang (scale, shape)`; `oms_dist_support.ex.c:919-922` and `:989-995` only hold if arg0 is the shape and arg1 the MEAN
- **Ours:** `sim/modules/process/src/kp.cpp:1662-1664`
- **What differs:** Two readings of the same pair live in the reference. We follow the attribute
  names: `erlang(0.5, 4)` is shape 4, scale 0.5, mean 2. Under `oms_dist_mean_compute` the same
  string is shape 0.5, mean 4. `weibull`'s helpers DO match its attribute names and match ours, so
  this looks like a genuine reference defect rather than a misread convention.
- **Observable:** A factor of k or 1/k on every Erlang draw, depending on which reading the
  kernel's pdf implements. No model in `std/` calls the helper for erlang, so the contradiction is
  latent there and cannot be settled from `std/`.

### N9 — four more OPNET distributions are missing, and `scripted` is not random at all

- **Module:** rng
- **Status:** open, unverified
- **Reference:** `base/dist_source.pr.m:9`; `oms_dist_support.ex.c:420-484`, `:663-681`, `:588-598`, `:1172-1187`, `:1190-1245`
- **Ours:** `sim/modules/rng/src/pdf_spec.cpp:39-43`; `sim/docs/cli.md:239-240`
- **What differs:** The census is eleven missing, not the seven `cli.md` names.
  `scripted(filename)` reads a csv or gdf into a table and plays it back cyclically -- `outcome =
  file[idx]; idx = (idx+1) % n` -- consuming NO draw from the generator. `oms_pareto` and
  `smoothed pareto` are also registered.
- **Observable:** A scenario whose attribute is `scripted(sizes.csv)` cannot be loaded here at
  all; there it replays the file in order and perturbs no other draw. The two pareto variants are
  reachable only by name and no model uses them.

### U1 — op_stat_valid means "this statistic is being probed" there and "the handle parses" here

- **Module:** results
- **Status:** open, unverified
- **Reference:** `ip/ip_dispatch.pr.c:11939-11946`, `:11948-11949`; `utilities/oms/oms_dim_stat_support.ex.c:381-400`
- **Ours:** `sim/modules/process/src/module.cpp:746-748`; `sim/modules/process/src/kp.cpp:941-947`
- **What differs:** The reference registers a statistic purely to test whether it was requested,
  and returns nil when it was not -- its own comment says "The only way to do that is to register
  the statistic and check the validity of the returned stathandle". Every successful registration
  here yields a handle for which `op_stat_valid` is unconditionally true.
- **Observable:** Three consequences. Every registered statistic produces a series here where only
  probed ones do there, so a run's result file holds a different set. Models that GATE WORK on the
  probe diverge structurally -- `ip_dispatch_ete_stats_init` returns early and never builds the
  per-conversation table, while we always build it. And the roughly 130 `op_stat_valid` guards our
  models carry are dead branches.

### U2 — the per-flow delay-variation sample uses the mean before the sample; the reference includes it

- **Module:** results
- **Status:** closed 2026-12-19, VERIFIED
- **Reference:** `ip/ip_dispatch.pr.c:12098` (`oms_stat_sample_add`) then `:12099`
  (`oms_stat_point_deviance_obtain`), which takes the average at
  `utilities/oms/oms_stat_support.ex.c:231` -- after the add
- **Ours:** `sim/modules/ip/src/forwarding.cpp:968-972`
- **What differs:** Add-then-measure against measure-then-add. Writing m_k for the running mean of
  the first k samples, the reference writes |x_k - m_k| and we write |x_k - m_(k-1)|. Since `x_k -
  m_k = ((k-1)/k)(x_k - m_(k-1))`, **the reference's value is exactly (k-1)/k of ours on every
  sample.** The reference is itself inconsistent: `oms_qm.ex.c:2911-2919` uses OUR order for
  queueing-delay jitter.
- **Observable:** `IP.End-to-end Delay Variation` sample 2 is half of ours, sample 3 two thirds,
  sample 10 nine tenths. The series converges but never coincides, and the early samples -- what a
  short validation case is made of -- are off by up to 2x.
- **Closed:** `forwarding.cpp` now increments the count and folds the sample into the mean before
  writing the deviation. Measured on the module's three-datagram acceptance case, with the fix
  reverted against applied: sample 2 is 20 us against 10 us (exactly 2x) and sample 3 is 30 us
  against 20 us (3/2x) -- the (k-1)/k arithmetic above, confirmed by measurement rather than
  derived. Three assertions fail before the fix.
- **The reference's own inconsistency is left alone, deliberately.** `oms_qm.ex.c:2911-2919` uses
  the opposite order for queueing-delay jitter. This finding is about
  `IP.End-to-end Delay Variation`, which `ip_dispatch` writes, so matching `ip_dispatch` is
  matching the statistic that bears the name. The queueing-delay series is a separate question and
  is not touched here. `netlab_ip_tests` is 16616 assertions in 116 cases.

### U3 — a model-computed variance divides by n there and by n-1 here

- **Module:** results
- **Status:** open, unverified
- **Reference:** `utilities/oms/oms_stat_support.ex.c:152-176`; used at `frelay/frms_frad_conn_v2.pr.c:2371-2373`, `:2381-2383`
- **Ours:** `sim/modules/results/src/stats.cpp:41-42`; `sim/modules/framerelay/src/access.cpp:26`
- **What differs:** Population variance via `E[X^2] - E[X]^2` with a clamp to 0 in `(-1e-12, 0)`,
  against our unbiased Welford `m2/(n-1)`. The accumulate-then-write order agrees; only the
  divisor and the summation method differ. `results.md` states our convention but not that the
  reference uses the other.
- **Observable:** The reference's value is ours times (n-1)/n: half at n=2, 90 % at n=10, within 1
  % past n=100. Its naive form also loses precision on tightly clustered delays -- hence its own
  clamp -- so the two disagree in the last digits even asymptotically.

### U4 — a dimensioned GLOBAL statistic collapses to one undimensioned series here

- **Module:** results
- **Status:** closed 2026-12-19, VERIFIED
- **Reference:** `utilities/oms/oms_dim_stat_support.ex.c:363-366` -- the `if`/`else` is LOCAL
  against GLOBAL and both arms pass `dim_stat_desc_handle_ptr->next_dim_index`:
  `op_stat_obj_reg (name, module_id, next_dim_index)` against
  `op_stat_reg (name, next_dim_index, (SimT_Stat_Scope) stat_type)`. The comment above it explains
  the split is only about `op_stat_obj_reg` not taking a scope, not about the index.
- **Ours:** `sim/modules/process/src/network.cpp:545-551`, `:520-543`, `:592-596`
- **What differs:** The reference registers globals with a dimension index exactly like locals.
  Ours keys `global_stat_names` on the name alone, merges every global record with that name
  whatever its index, and emits no `" [i]"` suffix -- unlike our own local path, which does.
- **Observable:** A model registering one name globally at indices 0..3 produces four series there
  and ONE here, holding all four sub-statistics interleaved by time. Any per-dimension reduction
  is unrecoverable from our output.
- **Closed, in the half that was real data loss.** `write_results` now opens one vector per
  `(name, dim_index)` and appends the same `" [i]"` suffix the LOCAL loop three lines above it
  already used -- that convention is ours and already measured, so the globals follow it instead
  of a second one being invented. `global_stat` gained an optional index, and `global_stat_keys()`
  enumerates the series rather than the names. `StatRec::dim_index` was already stored, so nothing
  had to be recorded differently; it was only ignored on lookup and on write-out.
- **Scope, machine-checked:** OSPF is the only producer of indexed GLOBAL statistics in the tree.
  Every `op_stat_reg` call site was checked: every other indexed registration is LOCAL, and BGP's
  four indexed traffic statistics in particular are all `StatScope::Local` with its two globals
  undimensioned. No validation case reads an OSPF per-area global vector, so nothing that is
  compared today is renamed. Sixty-four series (4 names x `kMaxAreaStat` = 16,
  `ospf/src/stats.cpp:87-93`) become sixty-four vectors instead of four.
- **Deliberately NOT changed, because it is not measured.** `global_stat_names()` keeps its
  name-only meaning and `global_stat(name)` still merges every index, so no existing caller and no
  determinism digest moves. Whether the reference's own `-record_gstats TRUE` capture emits one row
  per `(name, index)` or one row per name for a dimensioned global is **unmeasured**: answering it
  needs an OSPF scenario run on the reference install, which this change did not do. Re-keying the
  name list on the strength of a guess would have been the wrong trade.
- **Tests:** a process-level case registers one global name at indices 0, 1 and
  `kStatIndexNone` from two modules and asserts the merged lookup is unchanged, each index is
  separately reachable, an unregistered index is empty, and the run directory carries
  `G.Area [0]`, `G.Area [1]` and `G.Area`. The existing ospf per-area case had the comment "Area 0
  is area index 0", which until now could not be checked -- it now asserts index 0 holds the
  samples and areas 1..15 are empty, and that each of the four names really has `kMaxAreaStat`
  keys. With the write-out reverted the run directory has no `G.Area [0]` and the case fails.
  `netlab_process_tests` 4174 assertions in 99 cases; `netlab_ospf_tests` 2033 in 155.

### U5 — the dimension ceiling is not enforced, and an unprobed registration still burns a slot there

- **Module:** results
- **Status:** open, unverified
- **Reference:** `utilities/oms/oms_dim_stat_support.ex.c:350`, `:377`, `:381`, `:414`, `:196-200`, `:213-217`
- **Ours:** `sim/modules/process/src/kp.cpp:970-971`; `sim/modules/process/src/module.cpp:728-744`
- **What differs:** The reference gates registration on `next_dim_index < max_dim_size`,
  increments the index BEFORE the probe check so an unprobed registration consumes a slot, and
  past the ceiling returns nil and silently discards every write. Our `op_stat_dim_size_get` fails
  as Unimplemented and we append a record for any index with no ceiling at all.
- **Observable:** A statistic declared with dimension 10 that a model registers 12 of yields 10
  series plus 2 silently lost there and 12 here, so the two extra flows' traffic appears in our
  output and nothing in theirs. Models that read the dimension to size their own tables cannot do
  so here at all.

### U6 — the merge order of a global series within one instant is by object id, not write order

- **Module:** results
- **Status:** open, PLAUSIBLE
- **Reference:** `base/sink.pr.c:143-160`; `eigrp/eigrp_as.pr.c:1936-1956`
- **Ours:** `sim/modules/process/src/network.cpp:534-538`
- **What differs:** Ours stable-sorts on (time, module objid, sequence). The reference's models
  append to a shared global handle as their events fire.
- **Observable:** When two modules write the same global statistic at the same instant the sample
  order inside that instant can differ, changing the byte stream and the floating-point summation
  order of any reduction over it. Values and counts are unaffected. Our side is read; that the
  kernel appends in event order is an inference, since the global-series assembly is not in
  `std/`.
### M1 — CSPF is never invoked: the constrained path computation has no caller

- **Module:** mpls
- **Status:** closed 2026-12-18, VERIFIED -- `NodeData` carries the TE graph and
  `Rsvp::path_state_build` walks the configured hops the way `rsvp.pr.c:3900-4050` does: a strict
  hop as given, a loose hop as the destination of a `compute` from the hop reached so far, chained,
  with an unreachable hop ending the walk and the partial route discarded. The regression tests are
  `[m1]` in `sim/modules/mpls/tests/test_rsvp_proc.cpp`; the first reads `1 == 3` without the fix.
  **One deliberate deviation, see M25:** the reference picks at random among candidate paths and we
  do not.
- **Reference:** `rsvp.pr.c:3817` (`rsvp_explicit_route_to_dest_get`), dispatch at `:3929`, `:3952`, `:3973`
- **Ours:** `sim/modules/mpls/src/proc_rsvp.cpp:334-341`; `src/cspf.cpp:52`
- **What differs:** For every ERO hop that is not strict the reference calls `cspf_rte_compute`
  with bandwidth, delay, the include type and RC_Exclude and appends every returned hop to the
  ERO, breaking when none come back. Ours emits one `RouteHop` per configured hop and calls
  nothing: `grep -rn 'CspfGraph' src/ include/` hits only `cspf.cpp`, `cspf.hpp` and a test, and
  `NodeData` has no graph member.
- **Observable:** An LSP with a loose hop that is not a direct neighbour: the reference signals a
  Path over the full constrained sequence and the LSP comes up; ours produces a one-entry ERO,
  hits a null link, logs "route not found" and switches over. **Bandwidth, delay and resource-
  class constraints never influence path selection at all.** `mpls.md`'s open item says "a node
  whose graph is empty behaves exactly like the node with neither IGP" -- the graph is never read
  even when populated, which is the stronger statement and is not recorded.

### M2 — every rate statistic is written as value-then-zero in the reference; ours writes only the value

- **Module:** mpls
- **Status:** open, VERIFIED
- **Reference:** `mpls_mgr.pr.c:2267-2270`, `:2440-2443`, `:2276-2279`, `:2289-2291`; `rsvp.pr.c:1120-1146`, `:8550-8604`
- **Ours:** `sim/modules/mpls/src/proc_mpls_mgr.cpp:118-119`, `:126-127`; `src/proc_rsvp.cpp:609-638`, `:259-266`
- **What differs:** The reference pairs every rate write for all four `LSP.Traffic *` handles,
  `LSP.Utilization`, all six `Flows.*` rate handles, the five RSVP sent handles, the global sent
  handle and the four RSVP received handles. **Our own comment at `proc_mpls_mgr.cpp:117-118`
  describes the paired write; the code does not do it**, and `process/src/models.cpp:121-124`
  shows the codebase does it elsewhere.
- **Observable:** About twenty series carry half the sample count they should. Sum/time collection
  is unaffected; any time-average, sample-mean or as-is collection over `LSP.Traffic In/Out` or
  the RSVP message counters reads about double the reference's figure, and a plotted rate never
  falls back to zero between bursts.

### M3 — LSP.Utilization has a precise sampling rule in the reference and is never written here

- **Module:** mpls
- **Status:** open, VERIFIED
- **Reference:** `mpls_lib_support.ex.c:923`; `mpls_mgr.pr.c:2283-2291`, `:2418`, `:2075-2079`
- **Ours:** `sim/modules/mpls/src/proc_mpls_mgr.cpp:112-120`; `include/netlab/mpls/stats.hpp:29`
- **What differs:** The rule `mpls.md` says spec 26.14 could not establish: in
  `mpls_mgr_packet_in_stats_write` only, guarded by `lsp_type` being dynamic ELSP or LLSP and
  `nhlfe->bw > 0`, write `pk_size * 100.0 / nhlfe->bw` then 0, where `pk_size` is the LABELLED
  total size in bits. It is ingress-only: the out path is handed `data_rate = 0.0` and nils the
  handle. Ours registers the handle and has no write site.
- **Observable:** `LSP.Utilization` is an empty series in every run here; there it is a per-cent
  series on the head end of every DYNAMIC LSP with a bandwidth constraint, and empty for static
  LSPs, which never register it.

### M4 — topology LDP allocates no local label and builds no ILM entry

- **Module:** mpls
- **Status:** open, VERIFIED
- **Reference:** `mpls_ldp_topo.pr.c:506`, `:568`, `:574`, `:584`, `:371`, `:374`
- **Ours:** `sim/modules/mpls/src/proc_lsp.cpp:521-576`
- **What differs:** On an Add or Update redistribution the reference creates the FLM entry,
  allocates this node's own incoming label, binds label to FEC, creates ONE NHLFE PER EQUAL-COST
  NEXT HOP with a Swap operation, binds each into both the ILM and the FLM, and only then sends
  the Label Requests. Ours does only the last step; `allocate_new_label` and `bind_nhlfe_to_label`
  appear in `src/` only on the CR-LDP and RSVP paths.
- **Observable:** A plain-LDP transit LSR has an empty ILM for every IGP prefix, so a labelled
  packet for an LDP-learned FEC finds no incoming-label mapping and is popped or handed to IP
  instead of swapped. ECMP over LDP also collapses to one NHLFE.

### M5 — topology LDP answers a Label Request with label -1

- **Module:** mpls
- **Status:** open, VERIFIED
- **Reference:** `mpls_ldp_topo.pr.c:1276`, `:1317-1337`
- **Ours:** `sim/modules/mpls/src/proc_lsp.cpp:619-625`; `src/lib.cpp:232-241`; `src/proc_lsp.cpp:661`
- **What differs:** In the reference `binding_ptr->label` is the label allocated at redistribution
  time (finding M4). Here the only FTN entry a topology FEC ever gets comes from
  `label_mapping_packet_process` through `bind_nhlfe_to_fec`, whose `label` parameter defaults to
  `MPLSC_Label_Invalid` (-1), so the reply label is -1. Since -1 is not `MPLSC_NULL_LABEL`, the
  upstream LSR installs a PUSH NHLFE with outgoing label -1.
- **Observable:** Every plain-LDP Label Mapping for a FEC that already has a lazily built entry
  carries -1 on the wire, and the upstream node then labels traffic for that prefix with -1. A FEC
  with no entry at all is correctly answered with 3.

### M6 — a hello hold-timer expiry tears down only the adjacency: no LSP notification, no switchover

- **Module:** mpls
- **Status:** open, unverified
- **Reference:** `mpls_ldp_mgr.pr.c:1587-1617`, `:2578-2642`
- **Ours:** `sim/modules/mpls/src/proc_ldp.cpp:240-261`
- **What differs:** The reference walks the adjacency's upstream LSP list and for each operational
  LSP sets it false, raises an Ingress Notification with `MplsC_LDP_No_Route`, calls
  `mpls_support_lsp_mappings_reset(..., MPLSC_LSP_FAILURE, ...)` and at the ingress starts a
  switchover. Ours sets `session_up = false`, sends an Internal_Destroy the reference does NOT
  send here, and returns. `HelloAdjacency::upstream_lsps` is written and read nowhere.
- **Observable:** On a CR-LDP transit LSR whose adjacency times out, every LSP across it stays
  operational with unchanged FTN weights and the head end never learns; traffic keeps being pushed
  onto the dead LSP for the rest of the run.

### M7 — CR-LDP has no retry and no switchover path at all

- **Module:** mpls
- **Status:** open, unverified
- **Reference:** `mpls_ldp_mgr.pr.c:2394-2450`, `:3057-3117`, `:3121-3182`, `:2222`
- **Ours:** `sim/modules/mpls/src/proc_ldp.cpp:328-379`
- **What differs:** The reference computes `retry_immediately`, schedules the next attempt at now
  or now plus the retry timer, decrements `max_attempts` only when not immediate, writes
  `mpls_lsp_setup_failed` and re-enters the setup; `get_valid_route` skips any route with a hop
  failing `ip_rtab_addr_exists` and wraps. Ours picks `routes[min(next_attempt_rte, size-1)]`,
  validates no hop, never advances the index and creates the LSP manager unconditionally.
  `retry_events_` and `start_lsp_switchover` exist only on the Rsvp class.
- **Observable:** A CR-LDP LSP whose first configured route is unusable is attempted once and
  abandoned. With three routes and `max_attempts` 2 the reference signals seven attempts -- the
  figure spec 15.9 derives for RSVP -- and ours signals one.

### M8 — the failure interrupt does nothing but record whether this node failed

- **Module:** mpls
- **Status:** open, unverified
- **Reference:** `mpls_ldp_mgr.pr.c:2674-2781`, `:3013`, `:2822`
- **Ours:** `sim/modules/mpls/src/proc_ldp.cpp:219-222`
- **What differs:** On a failure the reference resolves the failed object's name, finds the
  adjacency by it, stamps `fail_time = op_sim_time()` on every LSP there, then destroys the
  adjacency when the matching `Detect_Immediately` attribute is set, and on recovery calls the
  adjacency recover path. Ours is one line setting `node_fail_status`. The two `Recovery
  Configuration` attributes are declared and read by nothing; `Detect_Immediately` is never
  compared.
- **Observable:** With the shipped defaults the reference tears the adjacency and its LSPs down on
  the failure interrupt; ours waits for the hello hold timer -- default 1000000 s, so never -- and
  then does nothing anyway. `fail_time` is never stamped on the LDP path, so the recovery and
  reroute statistics have no baseline.

### M9 — the LDP Notification handler ignores the status code, and nothing relays it upstream

- **Module:** mpls
- **Status:** open, unverified
- **Reference:** `mpls_ldp_mgr.pr.c:1465-1577`, `:1523`, `:1527`; `mpls_lsp_mgr.pr.c:1400-1420`
- **Ours:** `sim/modules/mpls/src/proc_ldp.cpp:620-630`; `src/proc_lsp.cpp:157-159`, `:203-224`
- **What differs:** The reference branches on the code: No_Route at a non-ingress relays to the
  LSP manager; No_Route at the ingress resets the mappings to failure, registers and writes
  `LSP.Traffic Reroute Time (seconds)` and starts a switchover; Label_Request_Aborted always
  relays plus a retry at the ingress; anything else does nothing. Its LSP manager forwards a
  Notification one further hop upstream when not the ingress. Ours relays every notification with
  no status code -- `LspManagerInfo` has no such member -- and maps any of them to
  `LDP_INTERNAL_ERROR`.
- **Observable:** An ingress receiving No_Route destroys its own LSP manager, writes no reroute-
  time sample and does not switch over; a No_Route raised at hop k of an n-hop CR-LSP stops at hop
  k-1 instead of walking back to the head end, so notification packet counts differ by k-1 per
  event.

### M10 — an admission-control failure sends the wrong error code and never asks the ingress to retry

- **Module:** mpls
- **Status:** open, VERIFIED
- **Reference:** `rsvp.pr.c:10488-10515`, `:11176`, `:4503-4532`, `:10928`
- **Ours:** `sim/modules/mpls/src/proc_rsvp.cpp:815-829`
- **What differs:** On a reservation failure the reference calls `rsvp_retry_lsp_setup`, which
  stamps `fail_time` and either handles the failure locally or SENDS A ResvTear UPSTREAM; sends
  `RsvpC_Err_LSP_Res_Not_Avail` -- code 7, `in_place_flag` 0, hop the session destination, routed
  towards it; and increments the reject counter. Ours sends only a ResvError with
  `RsvpC_Err_Admis_Cntrl_Fail` (1), `in_place_flag` true, node address the previous hop, to the
  previous hop; no ResvTear, no `fail_time`.
- **Observable:** On a bandwidth rejection at a transit LSR the reference's ResvTear reaches the
  head end, which switches over immediately; ours waits a whole retry timer. The wire error code
  is 1 instead of 7, and because `fail_time` is never set, `LSP.LSP Recovery Time (seconds)` is
  never produced after a bandwidth rejection.

### M11 — a Label Release is not propagated downstream

- **Module:** mpls
- **Status:** open, unverified
- **Reference:** `mpls_lsp_mgr.pr.c:1370-1393`; `mpls_ldp_mgr.pr.c:1443-1450`
- **Ours:** `sim/modules/mpls/src/proc_lsp.cpp:220-223`
- **What differs:** On a Label Release at a node that is not the last operational one, the
  reference switches the session ICI to the downstream neighbour, frees its resources and sends a
  further Release unless it is the egress. Ours sets the transition and sends nothing; there is no
  operational-status or last-operational-node concept in `LspInfo`.
- **Observable:** Tearing an n-hop CR-LSP from the head end produces one Label Release on the wire
  instead of n-1; every hop past the second keeps its label, its ILM entry and its reserved TE
  bandwidth for the rest of the run.

### M12 — every Resv message is 8 bytes short: the confirm address is never set

- **Module:** mpls
- **Status:** open, VERIFIED
- **Reference:** `rsvp.pr.c:4223`, `:4295`; size test at `rsvp_msg_support.ex.c:493`
- **Ours:** `sim/modules/mpls/src/rsvp.cpp:38`
- **What differs:** The reference's egress sets the confirm address to the session destination and
  it rides every Resv up the chain, so a one-sender Resv is 48 + 8 + (32 + 12) = 100 bytes.
  `nd_to_confirm_valid` is set nowhere in our `src/` -- only in a test -- so ours is 92.
- **Observable:** Every Resv is 92 bytes instead of 100: an 8 % under-count in `RSVP.Total RSVP
  Traffic Sent`, in the control-plane byte totals and in the `message_length` header field. The
  exact mirror of the Path-size error corrected in spec 14.4.

### M13 — state lifetimes use the local refresh timer instead of the message's own time value

- **Module:** mpls
- **Status:** open, VERIFIED
- **Reference:** `rsvp.pr.c:10590`, `:10955`
- **Ours:** `sim/modules/mpls/src/proc_rsvp.cpp:792`, `:877`, `:923`
- **What differs:** The reference takes the lifetime from the sender's advertised refresh period
  carried in the message; all three of our sites use this node's own jittered `refresh_timer_`.
  Since that is drawn per node as `(0.5 + uniform(1)) * refresh_timer`, the two differ by up to a
  factor of three. Ours also never extends the ingress path state when a Resv arrives.
- **Observable:** Every resv state's expiry instant, hence `RSVP.Number of Resv States` and the
  instant a state from a stopped sender is swept. For a 30 s configured interval the two lifetimes
  can be 45 s and 135 s on the same state.

### M14 — traffic trunks are never bound, so the dual token bucket is unreachable

- **Module:** mpls
- **Status:** open, VERIFIED for the binding; the bucket init rests on zero-fill
- **Reference:** `mpls_support.ex.c:214-234`, `:237-328`, `:2004-2020`
- **Ours:** `sim/modules/mpls/src/fec.cpp:69-78`; `src/lib.cpp:338-341`
- **What differs:** Two things. (a) `mpls_support_traffic_trunk_activate`'s comment "Initialize
  the other members of this TT" is followed by NO CODE, so the allocated block leaves both buckets
  at 0 and `last_update_time` at 0; ours starts both full at the activation instant. (b) More
  consequentially, `ftn_build`'s `trunk` parameter is defaulted at ALL THREE call sites in `src/`,
  so `LabelInfo::trunk` is never set and `traffic_conformance_check` at `forward.cpp:228` is dead.
- **Observable:** (a) A static LSP active from t = 0 whose first packet arrives at 1 ms: the
  reference's bucket holds `avg_bit_rate * 0.001` bits and the packet is non-conforming; ours
  admits it. (b) **No packet is ever policed by an MPLS traffic trunk in this port**, whatever the
  configured rates, and the traffic class on a pushed label always comes from the IP ToS rather
  than the trunk.

### M15 — the FTN is not built at all when a dynamic LSP's trunk name cannot be resolved

- **Module:** mpls
- **Status:** open, VERIFIED
- **Reference:** `mpls_lib_support.ex.c:975-985`; callers `rsvp.pr.c:10781`, `mpls_lsp_mgr.pr.c:899`
- **Ours:** `sim/modules/mpls/src/lib.cpp:317-344`
- **What differs:** The whole body of `mpls_support_ftn_build` -- NHLFE insert, FEC install, both
  binds -- is inside the `else` of a nil-trunk test, so an unresolvable trunk name writes a log
  entry and installs NOTHING. Ours binds every FEC regardless and merely skips the trunk instance.
  The STATIC parse path differs: it installs a dummy default trunk and skips the binding only if
  that too failed.
- **Observable:** An RSVP-TE or CR-LDP LSP whose traffic mapping names an undefined trunk comes up
  and carries no traffic at its ingress there; here it carries traffic normally.

### M16 — an emptying pop never clears the shim-header field, so the packet keeps 32 bits and the labelled flag

- **Module:** mpls
- **Status:** open, VERIFIED
- **Reference:** `mpls_mgr.pr.c:1703-1723`, `:4337`
- **Ours:** `sim/modules/mpls/src/forward.cpp:109`; `src/shim.cpp:78-84`
- **What differs:** The reference's `stack_size == 0` branch frees the list and never calls the
  only writer of the field nor any field strip, so the field is left SET and SIZED at 32 bits.
  Ours clears it and reduces the packet size by 32 per label. `spec-mpls.md:441` says "remove the
  shim header field from the packet", which the code does not do.
- **Observable:** A packet leaving the penultimate hop is 4 bytes larger there, and every
  downstream `op_pk_nfd_is_set("MPLS Shim Header")` test sees TRUE: `ip_rte_support.ex.c:888`
  skips the firewall, GTP and L2TP paths, and `ip_output_iface.pr.c:395` classifies with
  `mpls_support_phb_classifier` instead of `ip_qos_classifier`.

### M17 — static-LSP statistics are registered per role and partially; ours registers all eight everywhere

- **Module:** mpls
- **Status:** open, VERIFIED
- **Reference:** `mpls_mgr.pr.c:577`, `:636-663`, `:700-760`
- **Ours:** `sim/modules/mpls/src/proc_mpls_mgr.cpp:321`, `:392-399`; `src/stats.cpp:9-36`
- **What differs:** For a STATIC LSP the reference registers, guarded on the LSP type: at the
  ingress only `LSP.Traffic In` in bits and packets; at a transit hop NOTHING, because
  `directionality` is initialised to one-directional and never reassigned so the dual branch is
  dead; at the egress only `LSP.Traffic Out` in bits and packets plus `LSP.Delay`. Utilization,
  Setup Time, Recovery Time and Reroute Time are never registered for a static LSP at all. Ours
  registers eight handles for every role unconditionally.
- **Observable:** A static-LSP scenario here produces eight object statistics per LSP per node,
  including empty Traffic Out and Delay series at the ingress and a full set at every transit hop,
  where the reference produces two at the ingress, three at the egress and none in between.

### M18 — the ERO is consumed hop-by-hop and the egress is decided by node name

- **Module:** mpls
- **Status:** open, unverified -- NARROWED 2026-12-18: the L-bit third of this entry is closed
- **Reference:** `rsvp.pr.c:7950-7958`, `:9832-9849`, `:10195-10204`; L bit at `:4034`
- **Ours:** `sim/modules/mpls/src/proc_rsvp.cpp`, the Resv and label paths
- **What differs:** The reference never modifies the ERO: each node scans the whole list for an
  entry whose address is local and takes the one after it, and it answers with a label when the
  SESSION'S DESTINATION is one of its own, not when the ERO runs out. Ours erases the front entry
  on a NAME match and treats an empty ERO as being the egress.
- **Observable:** The ERO on the wire is full length at every hop there and shrinks by one here,
  and an LSP whose configured route does not end at the session destination terminates at a
  different node in the two models.
- **The L bit, closed 2026-12-18, VERIFIED:** the reference set LOOSE on every entry it built,
  strict configured hops included, and we wrote the configured hop type. The strict arm
  (`:3929-3945`) does not call CSPF -- it builds a one-element path vector holding the configured
  address -- but it falls into the SAME insertion loop as the CSPF arms, which ends in an
  unconditional `next_er_hop->L = LOOSE_HOP` (`:4034`), "so that subsequent hops look up the
  routing table in order to determine the outgoing interface, even if the next hop address is
  known" (`:4031-4033`). The apparent counter-example, `rsvp_next_igp_hop_get`, which does write
  `L` from a hop type, sits inside `#if 0` (`:4336-:4470`) and never runs; `:9857` is the only live
  reader and therefore never takes its STRICT_HOP branch. Sequenced deliberately BEFORE the
  ERO-consumption work above: `L` becomes load-bearing on the transit route query when that lands,
  so fixing it first means the later change inherits the reference's behaviour rather than
  silently changing transit next-hop selection.

### M19 — the record-route object records the upstream neighbour's address, not this node's

- **Module:** mpls
- **Status:** open, unverified
- **Reference:** `rsvp.pr.c:9641`, `:9636-9642`; `rsvp_support.ex.c:1063-1087`
- **Ours:** `sim/modules/mpls/src/proc_rsvp.cpp:677-682`
- **What differs:** The reference writes `my_ip_address`; ours writes the address the Path came
  from, so each RRO entry pairs this node's name with the PREVIOUS node's address. The reference
  also appends only on the first Path for a state; ours appends on every Path including refreshes.
- **Observable:** The RRO carried in the Path and echoed in the Resv. The reference reads
  `record_routes[size-2]->hop_address` as the egress's next hop and walks the same list for local
  protection -- both would be one hop off. Latent today, since we read the RRO for neither, but a
  wire-content mismatch a comparison would show, and duplicated entries grow with every refresh.

### M20 — a plain-LDP Label Mapping updates the wrong NHLFE, and creates one where the reference creates none

- **Module:** mpls
- **Status:** open, VERIFIED
- **Reference:** `mpls_ldp_topo.pr.c:1395`, `:1399-1402`, `:1337-1343`; `mpls_lib_support.ex.c:451-492`
- **Ours:** `sim/modules/mpls/src/proc_lsp.cpp:646-663`
- **What differs:** The reference picks, among the FEC's NHLFEs, the one whose outgoing interface
  matches the adjacency, and returns nil if none does. Ours takes `nhlfes.back()` irrespective of
  interface, and when there is no entry at all it BUILDS a fresh NHLFE and FTN binding -- the
  reference says explicitly at `:1337-1343` that it never creates an NHLFE in response to a
  mapping.
- **Observable:** With two equal-cost next hops for one prefix the reference stores each
  downstream label in the NHLFE facing that neighbour; ours stores both in the last-added one, so
  one LSP carries the other's outgoing label. An unsolicited or late mapping for an unknown FEC
  silently materialises an FTN entry here.

### M21 — blockade state is created on the wrong condition, duplicated, and the ResvErr is not forwarded

- **Module:** mpls
- **Status:** open, unverified
- **Reference:** `rsvp.pr.c:6546-6570`, `:6577-6641`, `:6692`
- **Ours:** `sim/modules/mpls/src/proc_rsvp.cpp:1024-1035`
- **What differs:** The reference requires a matching path state, the admission-control error code
  AND that the node is not the destination -- the head end makes no blockade state, it gets an
  application upcall. It then FINDS OR CREATES one with a lifetime of `refresh_timer *
  blockade_multiplier`, forwards the ResvErr to each matching resv state's next hop counting each
  as a Resv sent, and writes the state count. Ours tests only the error code, pushes
  unconditionally, forwards nothing and writes no statistic.
- **Observable:** `RSVP.Number of Blockade States` grows by one per received ResvErr, with
  duplicates accumulating for the whole blockade lifetime, and is produced at the head end too;
  the ResvErr stops at the first node instead of propagating.

### M22 — a per-flow bandwidth limit is enforced that TE admission control does not have

- **Module:** mpls
- **Status:** closed 2026-12-18, VERIFIED
- **Reference:** `ip/ip_te_support.ex.c:295-328`; `Maximum Bandwidth Per Flow` resolved at
  `rsvp/rsvp_support.ex.c:1241`, the absolute value discarded and only the percentage stored at
  `:1282`, consumed by `ip/ip_output_iface.pr.c:1867`
- **Ours:** `sim/modules/mpls/src/node.cpp`, `TeResources::reserve`
- **What differs:** The budget comparison itself agrees -- `reserved + bw <= max_reservable` is
  `avail_bw >= bw`. The extra per-flow gate does not exist on the TE path at all: the attribute it
  reads is classical-RSVP queue admission, not traffic engineering.
- **Observable:** An LSP whose bandwidth exceeds the per-flow maximum but fits the interface's
  remaining reservable bandwidth is admitted there and rejected here, adding one to `RSVP.Number
  of Rejected Requests` and triggering a switchover the reference never performs. Only bites on a
  configured value, since the shipped default is -1.
- **Closed:** the gate and the two fields that fed it are removed. The reading that settles it is
  not that the cap is imaginary but that it is somewhere else and means something else:
  `ip_te_resource_avail_check` switches on exactly two resource types, Bandwidth and Delay, and
  answers `default: FRET (OPC_COMPCODE_FAILURE)` for anything else; `Maximum Bandwidth Per Flow` is
  read at ONE site in the whole installation, which computes the absolute bit/s and throws it away,
  keeping only `max_reservable_bandwidth_per_flow_percent`; and that percentage is compared against
  a Tspec's bucket rate times a percentage of the PHYSICAL LINK rate by classical-RSVP queue
  admission, which answers `IP_IFACE_INSUFF_WEIGHT`. So the check belonged to an output interface's
  RSVP queue weight, not to a TE reservation, and to a fraction of the link rate rather than of the
  reservable pool. We had it in the wrong module, on the wrong quantity, against the wrong base.
  When classical-RSVP queue admission is modelled it belongs there, as a percentage. Nothing in
  this tree ever set the field -- one test section was its only writer -- so no figure moves; that
  section now asserts a 90 % single reservation is admitted and the interface budget alone refuses
  the next one.

### M23 — the three RSVP state-count statistics are sampled only at the refresh tick

- **Module:** mpls
- **Status:** open, unverified
- **Reference:** `rsvp.pr.c:8101`, `:7428-7432`, `:6692`, `:7225-7234`
- **Ours:** `sim/modules/mpls/src/proc_rsvp.cpp:1013-1021`
- **What differs:** The reference samples at the end of the refresh pass AND on every Path
  arrival, every PathTear (both counts) and every ResvErr. Ours is called only from the refresh
  action.
- **Observable:** `RSVP.Number of Path States` has one sample per Path arrival there and one per
  refresh interval here; a state created and deleted inside one interval is visible there and
  invisible here.

### M24 — the egress's reservation state: lifetime and reservation style

- **Module:** mpls
- **Status:** open, VERIFIED
- **Reference:** `rsvp.pr.c:4183-4186`, `:4289`
- **Ours:** `sim/modules/mpls/src/proc_rsvp.cpp:750`, `:757`
- **What differs:** The reference's egress resv state is given `OPC_DBL_INFINITY` and never
  expires, and every Resv it builds carries style `RsvpC_Style_Undef` (0). Ours gives the state a
  finite lifetime and stamps Fixed Filter (2).
- **Observable:** The style field on every Resv on the wire, 0 against 2 -- which also selects the
  wildcard against the fixed-filter update path in the reference's path-expiry branch; and if Path
  refreshes stop, ours deletes the egress resv state while the reference keeps it until a tear.

### M25 — five CSPF arithmetic differences, one permanent, one closed

- **Module:** mpls
- **Status:** open for four, **one WILL NOT BE CLOSED**, VERIFIED for the code. No longer latent:
  M1 closed on 2026-12-18, so CSPF is now called and these are live differences rather than
  unreachable ones.

  **The random path selection will not be reproduced.** `cspf_support.ex.c:355` picks among
  candidate paths with `floor (op_dist_uniform (n - 1) + 0.5)` -- a biased draw giving the end
  indices half the weight of the others -- and ours is a deterministic Dijkstra whose relaxation
  order is fixed by ordered maps keyed on node name. Reproducing it would make a result depend on
  the draw order and so on the partitioning, which `sim/CONTRACT.md` forbids outright:
  "Determinism is a contract, not an aspiration. Results are bit-identical across thread counts and
  partitionings." The contract wins. This is recorded as a permanent accepted deviation rather than
  an open finding, and it is the only one of the five that is.
- **Reference:** `ospf/cspf_support.ex.c:355`, `:261`, `:332`, `:533`, `:470-487`, `:276-345`,
  `:459`, `:584`; `include/cspf_defs.h:43`; `rsvp.pr.c:3862`, `:3973-3979`. **The file is under
  `ospf/`, not `mpls/`** -- there is no `mpls/cspf_support.ex.c` in the installation at all, and
  this entry pointed at the wrong directory until 2026-12-18.
- **Ours:** `sim/modules/mpls/src/cspf.cpp`; `src/path.cpp:106-110`; `include/netlab/mpls/path.hpp`
- **What differs:** Path selection is RANDOM -- `floor(uniform(n-1) + 0.5)` then remove, a biased
  pick giving the end indices half the weight -- against our deterministic Dijkstra. The delay
  constraint is a WHOLE-PATH filter: the per-edge case is a deliberate `break`, and the sum is
  checked afterwards; ours prunes during relaxation. There is a SECOND PASS on the delay graph
  when no cost-graph path satisfies the bound; ours has none. `include_all` IS read and selects
  Include-All semantics, where ours implements Include-Any only -- and `path.hpp:201`'s claim that
  it is "read by nothing, exactly as in the reference model" is true of the exported helper and
  false of the CSPF edge check.
- **Observable:** Each is a live path-selection difference now that M1 is closed. **The random pick
  is also a determinism hazard**, against `CONTRACT.md`, which is why it is the accepted deviation
  above.
- **The hop-count constraint, closed 2026-12-18, VERIFIED:** we enforced one and the reference
  enforces none. `CspfC_Resource_Type_Hop_Count` is declared at `include/cspf_defs.h:43` and used
  nowhere: neither switch over `resource_type` has a case for it -- not the per-link admission test
  at `ospf/cspf_support.ex.c:459`, which handles Bandwidth, RC_Include_All, RC_Include_Any,
  RC_Exclude and Delay, nor the per-path test at `:584` -- and no caller in the installation ever
  passes it to `cspf_constraint_info_list_create`, whose variadic builder would accept it and store
  it to be ignored. `grep -rn CspfC_Resource_Type_Hop_Count` over the whole installation returns
  that one declaration. `ConstraintInfo::max_hop_count` and the relaxation-time filter are removed.
  No result moves: nothing in this tree ever set the field -- one test section was its only writer
  -- so this is the removal of a feature we invented, not a behaviour change. Sequenced first of
  the three remaining because it touches the relaxation lines the whole-path delay filter has to
  rewrite.

### M26 — an LSP's End Time does not end the LSP

- **Module:** mpls
- **Status:** open, unverified
- **Reference:** `mpls_ldp_mgr.pr.c:2955-2959`, `:2978-3005`; `mpls_lib_support.ex.c:1250`; `mpls_lsp_mgr.pr.c:1782-1786`
- **Ours:** `sim/modules/mpls/src/proc_lsp.cpp:195-199`, `:208-211`
- **What differs:** The reference has two mechanisms: the LDP manager schedules an end-LSP action
  that clears `lsp_active`, informs the IGP when shortcuts are on and REMOVES THE LSP'S NHLFEs
  FROM EVERY LABEL SPACE; and the LSP manager separately schedules the release as a CALL
  interrupt, so no FSM activation and no transition. Ours has only the second, as a self interrupt
  consumed by a state exit that also sets the release transition. `grep -rn 'end_lsp' src/` is
  empty.
- **Observable:** Past End Time the reference removes the NHLFEs so traffic falls back to IP or
  the backup; ours sends the release but leaves the ingress push NHLFE and FTN entries installed,
  so the LSP keeps attracting traffic. Separately, the reference's ingress LSP manager stays alive
  while ours self-destructs.

### M27 — the configured-route walk ignores priority and never checks hop validity, in both protocols

- **Module:** mpls
- **Status:** open, unverified
- **Reference:** `rsvp.pr.c:11579-11644`; `mpls_ldp_mgr.pr.c:3121-3182`; pre-sorted by `mpls_path_support.ex.c:1951-1963`
- **Ours:** `sim/modules/mpls/src/proc_rsvp.cpp:320-333`, `:575-577`; `src/proc_ldp.cpp:349-351`
- **What differs:** The reference scans from the current index to the end of the PRIORITY-SORTED
  list, skips any route with a hop failing `ip_rtab_addr_exists`, returns the first fully valid
  one and advances the index AT SELECTION, wrapping. Ours clamps the index, checks no hop, and
  advances AT FAILURE. Our priority scan is computed and then discarded with `(void)best;`, and
  nothing in `src/` sorts the routes.
- **Observable:** Routes configured out of priority order are tried in configuration order; a
  route naming a non-existent hop is tried and fails per-hop instead of being skipped, costing one
  extra setup attempt per such route. The total attempt count before exhaustion is unchanged.

### M28 — a received Path that cannot be routed leaves its path state behind

- **Module:** mpls
- **Status:** open, unverified
- **Reference:** `rsvp.pr.c:8085-8092`
- **Ours:** `sim/modules/mpls/src/proc_rsvp.cpp:695`, `:710-715`
- **What differs:** Spec 15.2 correctly records that a LOCALLY ORIGINATED setup leaves its state
  behind on a route-query failure. The RECEIVED-Path path is the opposite: a freshly created state
  is removed and deallocated. Ours uses the leave-behind rule in both places.
- **Observable:** At a transit LSR that cannot resolve the next ERO hop, ours reports one extra
  path state until the next refresh tick, and that state joins the refresh pass's Path re-send.

### M29 — CR-LDP's setup-time sample goes into LSP.Traffic In in the reference; ours writes nothing

- **Module:** mpls
- **Status:** open, unverified
- **Reference:** `mpls_lsp_mgr.pr.c:1239-1243`; `LSP.Setup Time` is registered only at `rsvp.pr.c:4603`
- **Ours:** `sim/modules/mpls/src/proc_lsp.cpp:166-177`; `sim/docs/mpls.md:277-284`
- **What differs:** The reference DOES write a setup-time sample on every CR-LDP ingress, but into
  a handle registered under the TRAFFIC statistic's name -- the variable is still called
  `setup_time_lsh` -- so that LSP's `LSP.Traffic In (bits/sec)` series gets one sample whose value
  is a duration in seconds. `mpls.md` is right that `LSP.Setup Time` is RSVP-only, but its
  conclusion "a CR-LDP-only run produces no sample" is true of our port and false of the
  reference.
- **Observable:** A CR-LDP-only scenario shows one spurious sample per LSP in `LSP.Traffic In
  (bits/sec)` at head-end establishment there, and a clean series plus no setup figure here.

### M30 — the reroute-time and recovery-time writers are missing on the LDP path

- **Module:** mpls
- **Status:** open, unverified
- **Reference:** `mpls_lsp_mgr.pr.c:1247-1255`; `mpls_ldp_mgr.pr.c:1523-1527`
- **Ours:** `sim/modules/mpls/src/stats.cpp:28-33`; the only writer is `src/proc_mpls_mgr.cpp:251-252`
- **What differs:** Neither statistic has a writer on the LDP or CR-LDP path. The reference writes
  recovery time from the ingress LSP manager when a re-signalled LSP reaches the established state
  with a non-zero `fail_time`; ours writes it from `mpls_mgr` on the recovery notification
  instead.
- **Observable:** A CR-LDP run with a failure and recovery produces no `LSP.Traffic Reroute Time
  (seconds)` sample here, and its recovery-time sample lands at the mapping reset rather than at
  the LSP coming back up.

### M31 — the PHB encoding differs

- **Module:** mpls
- **Status:** open, VERIFIED for the encoding; PLAUSIBLE for the numeric observable
- **Reference:** `mpls_support.ex.c:489-517`, `:519-540`, `:466-487`, `:359-379`
- **Ours:** `sim/modules/mpls/include/netlab/mpls/exp_phb.hpp:18-24`
- **What differs:** The reference's PHB is a 6-bit DSCP with the PSC at bits 5-7 (`(phb & 0xE0) >>
  5`) and the drop precedence at bits 3-4 (`(phb & 0x18) >> 3`), which is what makes its AF11 = 40
  consistent with both converters -- note its own `create` uses `drop_class << 4` and is
  inconsistent with that, a reference defect. Ours packs the drop class at bit 8 and the PSC in
  the low byte. Our EXP extraction is `phb & 0x7` where the reference scans an eight-slot mapping
  array for the first index holding that PHB.
- **Observable:** The EXP bits written on a push or swap, and the queue the PHB classifier selects
  at the output interface, for any PHB that is not a low-three-bit value. Exact figures depend on
  the `"EXP to PHB"` data-definition file, which is not in the extracted library.

### M32 — the LSP identifier's id comes from the wrong counter

- **Module:** mpls
- **Status:** open, unverified
- **Reference:** `mpls_ldp_mgr.pr.c:2304`, `:2382`, `:407`
- **Ours:** `sim/modules/mpls/src/proc_ldp.cpp:337`, `:155`
- **What differs:** The reference's `lsp_id_counter` is incremented in the LSP-manager start,
  which runs for EVERY manager on the node -- ingress, transit and egress alike -- while
  `local_lsp_id` is set to 0 and never read again. Ours increments the counter the reference
  abandoned, and only at the ingress.
- **Observable:** On a node that heads one LSP and transits another, the reference's own LSP gets
  id 1 if the transit request arrived first and ours gets 0. The LSP hash key and the identifier
  on the wire differ.

### M33 — an LSP with Start Time exactly 0 starts at the scenario default instead of at 0

- **Module:** mpls
- **Status:** open, VERIFIED
- **Reference:** `mpls_ldp_mgr.pr.c:2935-2940`
- **Ours:** `sim/modules/mpls/src/proc_ldp.cpp:319-321`
- **What differs:** `>= 0` against our `<= 0`; they disagree at exactly 0.
- **Observable:** An LSP configured with `Start Time = 0` is signalled at t = 0 there and at the
  scenario-wide LSP start time here, shifting the whole setup sequence and that LSP's setup-time
  sample.

### M34 — the label space is created on demand by the reference; ours returns null and delivers to IP

- **Module:** mpls
- **Status:** open, VERIFIED
- **Reference:** `mpls_lib_support.ex.c:1644-1677`, `:600-608`
- **Ours:** `sim/modules/mpls/src/forward.cpp:216`, `:264`
- **What differs:** `mpls_label_space_handle_get` returns nil only when MPLS is disabled on the
  interface; otherwise it CREATES the space. And `mpls_nhlfe_from_label_find` calls
  `op_sim_end("Fatal MPLS Error:", "No next hop information found in MPLS Table")` on a nil
  handle. Ours returns nullptr from a map lookup and falls through.
- **Observable:** On an MPLS-enabled node whose interface has no label space yet, the reference
  enters the FEC branch, finds no FTN entry and discards; ours delivers to IP. For a labelled
  arrival with MPLS disabled, the reference ENDS THE SIMULATION and ours pops unknown labels down
  to one and delivers to IP. Currently unreachable because nothing in `ip` fills `mpls_fec_name`,
  a recorded open item.

### M35 — the invalid-binding log writes ERROR for a trunk where the reference writes WARNING

- **Module:** mpls
- **Status:** open, VERIFIED
- **Reference:** `mpls_notif_log_support.ex.c:98-105`
- **Ours:** `sim/modules/mpls/src/log.cpp:58-65`
- **What differs:** The reference sets the severity string to `"WARNING:"` for the trunk case and
  `"ERROR(S):"` for the FEC and LSP cases; ours writes `"ERROR(S)"` for all three.
- **Observable:** The severity word in the configuration log, and therefore whether the entry
  reads as a warning or an error in the log viewer.

### M36 — freed NHLFE indices come back in lowest-index order there and FIFO order here

- **Module:** mpls
- **Status:** open, VERIFIED
- **Reference:** `mpls_lib_support.ex.c:356-390`
- **Ours:** `sim/modules/mpls/src/lib.cpp:104-120`
- **What differs:** `mpls_nhlfe_into_label_space_insert` scans for the first nil hole and reuses
  it, appending only when there is none; our `freed_nhlfes_` is a FIFO deque.
- **Observable:** Free index 5 then index 2: the reference's next allocation returns 2 and ours
  returns 5. NHLFE table indices, and so the order of any dump of the table. Forwarding itself is
  unaffected, since the selectors read the binding list rather than the index.

### M37 — the openrec state leaves to operational unconditionally in the reference

- **Module:** mpls
- **Status:** open, unverified
- **Reference:** `mpls_session_mgr.pr.c:465`, `:35`, `:718-751`
- **Ours:** `sim/modules/mpls/src/proc_ldp.cpp:927-939`, `:956`
- **What differs:** The reference's `rcvd_keepalive_message` is a TEMP VAR INITIALISED TRUE, so
  the openrec-to-operational arc is effectively unconditional even when the exit executive saw a
  non-KeepAlive, and the condition is tested before the error arc. Ours sets a member only on an
  actual KeepAlive, so a non-KeepAlive takes the error arc to nonexist. The symmetric opensent
  case is conditional in both.
- **Observable:** A peer that answers an Initialization with something other than a KeepAlive
  drives the reference session into operational anyway; ours resets it. Needs a malformed or
  reordered exchange to trigger.

### M38 — two small writer-side differences

- **Module:** mpls
- **Status:** open, VERIFIED
- **Reference:** `rsvp.pr.c:4871-4872` against `:4885-4903`; `mpls_support.ex.c:430-460`
- **Ours:** `sim/modules/mpls/src/proc_rsvp.cpp:564-569`; `src/exp_phb.cpp:10-13`
- **What differs:** The setup-failed notification is given the wrong timestamp: the reference
  passes `start_time` BEFORE it is recomputed, i.e. the failed attempt's time, and ours computes
  the next attempt first and passes that -- `spec-mpls.md` 15.9's "next attempt time" is also
  wrong. And `std_drop_class_from_exp_table_get` returns 3 for an out-of-range EXP and 1 when the
  map is absent, else the mapped value; ours returns 0 unconditionally.
- **Observable:** The timestamp inside the notification log line. The drop-class helper has no
  caller in our `src/`, so it has no observable today.
### K1 — ICI formats declare a per-attribute default value; ours initialises every attribute to zero

- **Module:** process
- **Status:** closed 2026-12-18, VERIFIED -- `FieldDef` carries the default the reference's format
  file declares, and every module that declares one of these ICIs declares it. The regression test
  is `sim/modules/ip/tests/test_forwarding.cpp` `[k1]`: an ICI with only the five attributes the
  reference's TCP sets now reads TTL 32 and out_intf_index -50, and reads 0 and 0 without the fix.
  `netlab_format_agreement_tests` folds the default into the signature it compares, which
  immediately found a **second instance of the same defect** -- `apps` declared `tpal_req`,
  `tpal_ind` and `tpal_serv_reg` without defaults, so in an apps-first network every `tpal_req`
  carried an AAL Type of 0 instead of 5. `udp`'s module-local `default_table()` is gone, and
  `sim/tools/opnet/ici_default_check.py` checks all seven declarations against the reference files
  in both directions.
- **Reference:** `ip/inet_encap_req.ic.m`, `ip/ip_encap_req_v4.ic.m`, `ip/ip_mac_req.ic.m`, `tcp/tcp_command_v3.ic.m`, `ip/ip_qos_info.ic.m` (all readable with `strings -n 1`); `ip/ip_encap_v4.pr.c:471`, `:508-509`
- **Ours:** `sim/modules/packet/include/netlab/packet/format.hpp:17-33`; `sim/modules/packet/src/record.cpp:7-12`; `sim/modules/ip/src/formats.cpp:89`; `sim/modules/tcp/src/conn.cpp:1415-1427`; `sim/modules/ip/src/encap.cpp:221-261`
- **What differs:** **The reference's `.ic.m` and `.pk.m` files are readable as text** -- each ICI
  record is `@@@<name>@<type>@<default>@<flag>@` -- and nobody on this project had read them;
  `process.md` §1 records decoding the `.pr.m` layout and does not mention these. `inet_encap_req`
  declares `TTL@integer@32`, `out_intf_index@integer@-50`, `version@integer@6`,
  `src_mac_addr@integer@-1`, `vrf_index@integer@-1`. `op_ici_create` initialises to those values,
  which is why `ip_encap_v4.pr.c:508` can test `if (-1 != vrf_index)` after an unguarded read. Our
  `FieldDef` cannot express a default and `Record`'s constructor fills every attribute with the
  kind's zero.
- **Observable:** **Live in this tree.** `tcp/src/conn.cpp:1415-1427` creates `inet_encap_req` and
  sets exactly the five attributes the reference's TCP sets, relying on the format for the rest.
  Ours arrive as zero, so `ip/src/encap.cpp:226` reads `TTL == 0` -- which passes its own range
  test, so `d.ttl = 0` rather than `kTtlUnset`, and `forwarding.cpp:415` never substitutes the
  default 32 -- and `:239` reads `out_intf_index == 0`, which is not `kIfaceInvalid`, so
  `:258-261` installs an `ip_rte_req_v4` that forces **every TCP datagram out interface 0 with no
  route lookup**. Three modules already carry hand-written workarounds:
  `udp/src/formats.cpp:270-320` is a module-local `default_table()`, and ospf, isis and eigrp
  write the sentinels by hand. `ip/src/formats.cpp:89` records the gap as a one-line comment.

### K2 — an attribute with no declared default must make op_ici_attr_get FAIL; ours returns zero and succeeds

- **Module:** process, udp, tcp, ip, apps
- **Status:** closed 2026-12-18, VERIFIED. `op_ici_attr_get` now fails on an attribute whose format
  declares no default, which K3's per-field flag made a one-function change: an undeclared field is
  `unset`, and `ici_get` refuses it. Scoped to ICIs deliberately -- the evidence is the `.ic.m`
  files and the ICI call sites, and `op_pk_nfd_get` keeps returning the value whether set or not,
  which is why `tcp_conn_v3.pr.c:6227` guards it with `op_pk_nfd_is_set` instead of relying on the
  get to fail.

  **This found a mistake in K1's own reasoning, and it is worth recording as such.** `@OPC_NIL@` is
  NOT the empty default. `rip/udp_command_inet.ic.m` carries `src_addr@structure@OPC_NIL@` and,
  three lines above, `rem_addr@structure@@`: the first HAS a value, the nil one, and reads as set;
  the second has none. K1's comment in `sim/modules/tcp/src/formats.cpp` said OPC_NIL "is the empty
  string, already the kind's zero" and left it undeclared -- true about the VALUE and wrong about
  the STATE, and invisible until the get started failing. `sim/tools/opnet/ici_default_check.py`
  could not catch it because it skipped `('', 'OPC_NIL')` as one case and answered `NON-INT` for
  every string-carried attribute, so no string attribute was ever checked.

  The rewritten audit covers the nine matching reference files rather than a hand-written seven
  (the two it lacked, `rip/udp_command_v3` and `rip/udp_command_inet`, are where this surfaced),
  separates the two tokens, checks string and real attributes, and reads from each helper's own
  definition whether it declares a nil default instead of assuming it from the name. It then found
  **thirteen more undeclared defaults**, every one confirmed against the reference: six OPC_NIL
  structures in `tpal_req`, `tpal_ind`'s `Session ID` and `Application ID` and `Remote Address`,
  `tpal_serv_reg`'s `Service Name@0` and `Popularity@0.0`, and `RSVP Packet Route Info` in three
  formats. `handle()` now carries the nil default in all three modules, because every handle
  attribute in all nine files is declared nil.
- **Reference:** `ip/ip_encap_req_v4.ic.m` (`dest_addr@integer@@`, `multicast_major_port@integer@@` -- empty default); `ip/ip_encap_ind_v4.ic.m` (six such); `ip/ip_encap_v4.pr.c:393-400`, `:299-320`; `tpal/tpal_intf_fr_v2.pr.c:1060-1064`
- **Ours:** `sim/modules/process/src/kp.cpp:853`, `:885-888`
- **What differs:** An EMPTY default field in the `.ic.m` is a third state -- the attribute is in
  the format but has no value until written -- and the get fails for it. `ip_encap_v4` uses
  exactly that to tell "the higher layer did not name a multicast major port" (warn, use 0) from a
  port it did name. Ours cannot: `rec_get` always succeeds with zero, and `op_ici_attr_exists`
  answers from the format alone.
- **Observable:** Every `== OPC_COMPCODE_FAILURE` branch in a ported model is dead and "not
  specified" becomes "specified as 0": for `multicast_major_port` that is port 0 rather than a
  warning; for `ip_encap_ind_v4`'s `src_addr` and `interface_received` it is 0.0.0.0 and interface
  0 rather than "unknown".

### K3 — op_pk_nfd_is_set is a per-field set flag, not "the value differs from zero"

- **Module:** process, packet
- **Status:** closed 2026-12-18, VERIFIED -- `Record` carries a flag per field, declared by the
  format (`FieldDef::initially_set`), raised by `set_at` (the single funnel every setter goes
  through) and lowered by a strip or a destructive get. `op_pk_nfd_is_set` and `op_pk_fd_is_set`
  read it. `value_is_set` is deleted, and that it compiled with no other caller is itself the proof
  that nothing else depended on the value-derived definition. Regression tests: the four `[k3]`
  cases in `sim/modules/packet/tests/test_format.cpp`; removing the one line that raises the flag
  fails eight of their assertions.

  **The Observable below overstated our exposure, and the correction matters.** Nothing in this
  tree called `op_pk_nfd_is_set` in production code -- only the KP's own tests did. Our `tcp` module
  tracks which options a segment carries in a `set_options` bitmask of its own, which is not a field
  of `tcp/tcp_seg_v2.pk.m` at all, so window scaling worked here by a different mechanism than the
  reference's and was never broken. **So this was a defect in the primitive with no live
  consequence in our tree**, and the three observables are what would have broken on porting the
  176 + 30 call sites, not what did break. `set_options` is now a redundant workaround; removing it
  in favour of the real mechanism is worth doing and is not done here.
- **Reference:** `x25/x25_funcs.ex.c:288-293`, `:393-397`; `tcp/tcp_conn_v3.pr.c:3440-3447`, `:921`, `:6227-6245`; `ip/ip_rte_support.ex.c:1563`, `:12202-12214`; `ip/ip_dispatch.pr.c:9143`; and the format files themselves carry a per-field `set`/`unset` token after the size -- 377 `unset` and 699 `set` across `*/*.pk.m`
- **Ours:** `sim/modules/process/src/kp.cpp:116-126`, `:519-523`, `:584-588`
- **What differs:** The reference keeps a boolean per field, set by any setter and cleared by a
  strip, with the format declaring its initial state. `x25_funcs` uses it purely as "did the set
  succeed", so a legal code of 0 must read as set. Ours recomputes it from the value, so anything
  written as 0, 0.0, "" or an empty byte string reads back as unset.
- **Observable:** **TCP window scaling is never negotiated when the computed shift is 0 -- which
  is the default configuration**, because the default receive buffer is below 64 KiB and
  `op_pk_nfd_is_set("Window Scaling Option")` is the only thing that enables it on the peer. X.25
  clear or reset with cause 0 (the "no additional information" code) takes a fatal error. A PE
  router's first VRF, index 0, is indistinguishable from "no VRF", so its packets go through the
  common table. 176 plus 30 call sites depend on it.

### K4 — op_pk_bulk_size_set is ADDITIONAL to the format's field sizes; ours replaces them

- **Module:** process
- **Status:** closed 2026-12-18, VERIFIED
- **Reference:** `ip/ip_encap_v4.pr.c:492-498`, `:549`; `ip/ip_dgram_sup.ex.c:231-237`; `wimax/wimax_support.ex.c:3338-3342`; `rip/rip_v3.pr.c:1613`; `eigrp/eigrp_msg_support.ex.c:302`; `ip/ip_dgram_v4.pk.m` declares `data` = packet, size **0**, while `tcp/tcp_seg_v2.pk.m` declares `data` = packet, size **inherited**
- **Ours:** `sim/modules/process/src/kp.cpp`; `sim/modules/packet/src/packet.cpp`; `sim/modules/packet/src/record.cpp`; `sim/modules/packet/src/format.cpp`
- **What differs:** Reference total = sum of declared field sizes + bulk + encapsulated, and a
  packet field contributes its DECLARED size, which may be 0, a number, or inherited. Ours had one
  slot -- either an abstract override or the field sum -- and a packet field was always inherited;
  `format.cpp` refused to give one a width at all. So the reference's documented idiom, a zero-
  sized `data` field plus a bulk size, dropped our 160-bit IP header or double-counted the payload.
- **Observable:** Any model following that idiom reported a datagram 20 bytes short or double-
  counted. Three modules stated the deviation --
  `bgp/include/netlab/bgp/formats.hpp` spelled it out -- yet **`process-kp-coverage.md`
  marked `op_pk_bulk_size_set` implemented with no note**, i.e. claimed the same observable
  semantics.
- **Closed:** a packet now carries `bulk` as a slot of its own, added to whichever structural size
  applies, and `FieldDef` carries `PacketFieldSize`, so a nested-packet field either inherits the
  packet it holds (the reference's `inherited`, which is what `tcp_seg_v2.pk.m` and
  `ethernet_v2.pk.m` declare) or is charged a declared width, zero included (what
  `ip_dgram_v4.pk.m` declares). An unformatted packet carries its size as bulk, so
  `op_pk_bulk_size_get` on one reports that size as the reference's does. The two TCP sites that
  used `op_pk_bulk_size_set` as an override now say `set_abstract_size`, which is what they meant;
  every size in the tree is unchanged. What `op_pk_total_size_set` solves for is a separate
  difference and is recorded as K10.

### K10 — op_pk_total_size_set solves for the bulk size in the reference and for the structural size here

- **Module:** process
- **Status:** open, VERIFIED
- **Reference:** `ethernet/ethernet_mac_v2.pr.c:1391`; `ip/ip_rte_support.ex.c:5077`, `:5139`; `rsvp/rsvp_msg_support.ex.c:332`; `applications/tpal_app_support.ex.c:307`, `:459`
- **Ours:** `sim/modules/process/src/kp.cpp`, `op_pk_total_size_set`
- **What differs:** The reference installs a total size by adjusting the unstructured bulk and
  leaving every declared field size alone, so a total smaller than the structure already occupies
  cannot be expressed and the call FAILS -- which is why two of its call sites test the return
  value. Ours solves for this layer's structural override and clears the bulk, so it fails only
  when the requested total is below the encapsulated payload.
- **Observable:** Two consequences. A model that sets the total and then writes a variable-width
  field sees the total move in the reference and stay put here. And a model that asks for a total
  below its own field sum is refused there and obeyed here. The second is why this is still open
  rather than fixed with K4: our application formats declare real field widths where the
  reference's declare pseudo fields of size zero, and several of our models
  (`apps/src/common.cpp` `gna_pk_create`, `apps/src/custom.cpp`) set the total before writing the
  packet's strings. Closing K10 means first making those formats declare pseudo fields the way the
  reference's do, which needs a string field that holds a value and is charged nothing -- a third
  state our `FieldDef` cannot yet express.

### K5 — op_stat_valid must be false for a statistic the user is not collecting

- **Module:** process
- **Status:** open, VERIFIED -- the same defect as U1, from the KP side
- **Reference:** `ip/ip_dispatch.pr.c:11938-11949`; `tcp/tcp_conn_v3.pr.c:1230-1234`, `:1544-1546`, `:1553-1557`
- **Ours:** `sim/modules/process/src/module.cpp:728-748`
- **What differs:** Registering and testing the returned handle is, in the reference's own words,
  "the only way" a model can ask whether the user wants a statistic. We have no notion of
  "requested", so the answer is always yes. Recorded twice because it is both a KP contract and an
  output-shape difference; see U1.
- **Observable:** The "register, test, then decide whether to build the collection machinery"
  idiom collapses to "always build it" -- for `ip_dispatch` a per-conversation delay table and
  per-packet bookkeeping the reference skips. 288 `op_stat_valid` call sites against 2383
  `op_stat_reg` sites.

### K6 — pointer and structure fields carry a copy and a destroy procedure; ours stores a bare pointer

- **Module:** process
- **Status:** open, VERIFIED for the signature; PLAUSIBLE for the non-op_pk_copy paths
- **Reference:** `utilities/oms/oms_rr.ex.c:348-349`; `rip/rip_v3.pr.c:1609-1611`; `tcp/tcp_manager_v3.pr.c:714`; `docsis/docsis_msg_support.ex.c:279-282`; `rtp/rtp_session_cli.pr.c:515`; `ethernet/ethernet_mac_v2.pr.c:1292`
- **Ours:** `sim/modules/process/src/kp.cpp:462-465`, `:627-633`, `:505-510`; `include/netlab/process/kp.hpp:226`, `:260-261`
- **What differs:** The reference's setters take `(ptr, size_bits, copy_proc, free_proc, sizeof)`;
  the kernel calls the copy procedure from `op_pk_copy` and the free procedure from
  `op_pk_destroy`, so a structure field is deep-copied with the packet and freed with it. Ours
  stores the pointer as a `uint64_t` with no procedures. The coverage table marks these *adapted*
  with the note "pointer stored in an unsigned field", which names the storage but not the
  lifetime contract it drops.
- **Observable:** `op_pk_copy` of a packet carrying a structure field yields two packets aliasing
  one heap object where the reference gives each its own, and `op_pk_destroy` leaks it where the
  reference frees it. For the Ethernet VLAN tag, the TCP segment-fields struct, the RIP update set
  and the DOCSIS MAC header that is a double-ownership bug on every copy -- and the fragment and
  multicast replication paths copy. 41 plus 57 sites, plus the structure-valued share of 1535
  `op_pk_nfd_set` sites.

### K7 — numbered fields outside the format are legal; ours rejects any index past the field count

- **Module:** process
- **Status:** open, VERIFIED
- **Reference:** `include/ip_dgram_sup.h:35-38` -- "Numbered fields of zero length used for special purposes" -- `VRF_INDEX 1000`, `ROUTE_RECORD 500`, `6PE 501`; `include/oms_rr.h:51`; users `ip/ip_encap_v4.pr.c:509`, `ip/ip_rte_support.ex.c:1563`, `:12202`, `:12214`, `mpls/mpls_mgr.pr.c:4203-4204`, `utilities/oms/oms_rr.ex.c:348`, `:363`
- **Ours:** `sim/modules/process/src/kp.cpp:577-588`, `:627-639` and the rest of the `op_pk_fd_*` family
- **What differs:** The reference's indexed-field API addresses a SPARSE MAP: a setter creates a
  field at any index with an explicit bit size (0 for a pseudo-field), a strip deletes it, and
  `is_set` reports presence. Ours is a dense array bounded by the registered format, every entry
  guarded by `index >= fields().size()`. The reference's setter also carries a bit-size argument
  our three-argument signature has no slot for -- the same missing concept as K4.
- **Observable:** The MPLS L3VPN VRF hand-off from `ip_encap` and `mpls_mgr` into the route-table
  choice, the route-record option and the 6PE flag are unportable: every call returns `NotFound`.

### K8 — a procedure interrupt runs with no current process; the reference runs it as the scheduling process

- **Module:** process
- **Status:** closed 2026-12-18, VERIFIED for the contract; PLAUSIBLE for op_pro_self inside one
- **Reference:** `tcp/tcp_conn_v3.pr.c:2487-2600` (`tcp_timeout_retrans` ignores both arguments and still reads and writes `snd_una`, `dup_ack_cnt`, `syn_rcvd`, all `#define`d onto `op_sv_ptr`), scheduled at `:253`, `:263`, `:273`, `:2413`, `:2438`, `:2463` with a nil argument from a CHILD process; same shape at `:2739`, `:2766`
- **Ours:** `sim/modules/process/src/module.cpp`, `schedule_call` and `handle`
- **What differs:** Nothing but "the scheduling process is made current" explains a callback that
  takes no state pointer and still reaches the right connection's state vector. Ours called
  `env->fn(env->arg)` with no dispatch, so `cur_proc_` stayed null.
- **Observable:** Inside such a callback `op_pro_self`, `op_pro_argmem_access`,
  `op_pro_parmem_access` and `op_dist_outcome` all failed with `NoContext`;
  `op_intrpt_schedule_self` silently targeted the module's ROOT instead of the scheduling child;
  and `op_intrpt_clear_self()` passed an invalid handle whose `!p.valid()` clause then cancelled
  **every** pending self interrupt of the module -- all sibling connections' timers. Latent,
  because our `std::function` lets a C++ model capture its state and no model of ours called
  `op_pro_self` or `op_intrpt_clear_self` from a callback; but `op_intrpt_schedule_call` has 437
  model call sites and is how the reference's TCP, OSPF and RSVP timers are built, so the silent
  sibling-timer cancellation was the worst of the latent failures -- very hard to diagnose once a
  model triggered it.
- **Closed:** `schedule_call` records the scheduling process in the envelope's target, and the
  `Procedure` arm of `handle` makes it current before calling the function. Deliberately NOT an
  invocation: the reference calls a C function, it does not drive the state machine, so no
  transition runs and the FSM does not advance. `ScopedContext`'s destructor restores the previous
  value, and a process destroyed between the schedule and the firing leaves `process()` null, so
  the callback then runs exactly as it did before -- no new failure mode. The second argument the
  reference's callbacks take (`(void* input_ptr, int code)`) is still absent from our signature,
  and is still compensated: `op_intrpt_code()` works inside the callback.

### K9 — op_pk_tree_id returns the immediate parent's id, not the root of the copy tree

- **Module:** process
- **Status:** open, PLAUSIBLE
- **Reference:** `umts/umts_support.ex.c:4244-4262`, `:4218-4225`, `:4134`; a real two-level chain at `ip/ip_rte_support.ex.c:3197` then `:5057`
- **Ours:** `sim/modules/packet/src/packet.cpp:65-71`
- **What differs:** Ours agrees for an original and for one copy, and diverges from the second
  copy on. The name, the UMTS comments and the always-paired id logging all point one way, but no
  call site forces it; the coverage table already marks this *adapted*.
- **Observable:** Duplicate detection by tree id -- UMTS repeaters, wireless pipeline duplicates
  -- fails to match packets more than one copy from the original. What would settle it: one
  reference site comparing the tree ids of two packets known to be copies at different depths.
### P1 — the Light Browsing page's inline row requests 5 objects, not 1

- **Module:** apps
- **Status:** closed 2026-12-18, VERIFIED -- the shipped definition, so every HTTP scenario
- **Reference:** `application_config.pr.m:@66486` (the `Light Browsing` symbol, Page Properties row 1 -- ONE attribute, `Object Size = Small Image`); default at `:@78651` (`Number of Objects … constant (5)`)
- **Ours:** `sim/modules/apps/src/config.cpp`
- **What differs:** The row 1 record overrides exactly one attribute, so `Number of Objects` keeps
  the attribute default `constant (5)`. Ours wrote `constant (1)`. Row 0 does override both and
  we matched there. The spec was corrected with the finding.
- **Observable:** Every page of the shipped `Web Browsing (Light HTTP1.1)` definition: 6 objects
  per page and about 1525 bytes there, against 2 objects and about 705 bytes here -- roughly **3x
  the `Downloaded Objects` count and 2.2x the HTTP bytes**, and a different `Page Response Time`.
- **Closed:** the row now carries `constant (5)`. The attribute count is the proof and was read
  from the bytes: row 0 of the symbol carries `00 00 00 02` and row 1 `00 00 00 01`, against the
  known-good layout of `Hello Interval`/`Split Horizon`-style records. The default record at
  `@78651` is `constant (5)`; `@78623` is the units record (`objects per page`), which the entry
  had cited as the default. `HttpPageRow`'s own member default was already `constant (5)` -- it was
  the transcribed row that overrode it, so the test pins both sides.

### P2 — the shipped Example Tasks custom-application table bears almost no relation to the reference's

- **Module:** apps
- **Status:** open, VERIFIED
- **Reference:** `task_config.pr.m:@771`, `@898`, `@1066`, `@1632`, `@8444`
- **Ours:** `sim/modules/apps/src/config.cpp:464-487`
- **What differs:** The reference's `ssl_handshake` has EIGHT phases and `ssl_client_authenticate`
  ELEVEN, each sourced from the literal tier names `server`/`client`, `Start Phase After =
  Application Starts` on the first and `Previous Phase Ends` on all the rest, `Dest->Source
  Traffic = No Response`, a Concurrent pattern and `End Phase When = Final Request Arrives at
  Destination`. Ours builds 3 + 2 phases, names them with spaces, sources them from the
  `Originating Source` symbols, puts a 4-byte RESPONSE on every phase, leaves `start_after` at its
  default for ALL phases, and uses a serial pattern.
- **Observable:** A scenario on the shipped example task sends eight one-way 4-byte requests in
  sequence there, against three request/response exchanges **started all at once** here -- because
  all our phases carry `Application Starts`, `TaskMgr::init_enter` launches them concurrently
  (`src/custom.cpp:256-259`). Packet count, direction, phase count, task response time and `Custom
  Application.Application Response Time` all differ.

### P3 — the Searching page's inline object size is a Medium Image draw, not a constant

- **Module:** apps
- **Status:** closed 2026-12-18, VERIFIED
- **Reference:** `application_config.pr.m:@67807` (row 1 overrides only `Number of Objects`); default at `:@77499` (`Object Size … Medium Image`), symbol at `:@78119` (`Medium Image = uniform_int (500, 2000)`)
- **Ours:** `sim/modules/apps/src/config.cpp`
- **What differs:** Row 1 overrides one attribute, so `Object Size` keeps the default symbol
  `Medium Image`. Ours wrote `constant (1000)`. The spec was corrected with the finding.
- **Observable:** Two inline objects of mean 1250 bytes drawn from a 500-2000 uniform, against two
  deterministic 1000-byte objects: about 25 % more INLINE bytes -- 17 % more page bytes once the
  1000-byte header is counted -- and an `Object Response Time` that has variance where ours had
  none. Narrower than P1's: `Searching` is not in the shipped 16-row Application Definitions table,
  so it is reachable only when a user selects the symbol, and no scenario of ours did.
- **Closed:** the row now carries the resolved `uniform_int (500, 2000)`, which is the convention
  the other symbol rows already use. `@78119` is the symbol-table entry, not the default; the
  default record is `Medium Image` at `@77499`, read from the bytes the same way as P1's.

### P4 — a phase's Dest->Source interpacket time defaults to exponential (1.0), not constant (0)

- **Module:** apps
- **Status:** open, VERIFIED
- **Reference:** `task_config.pr.m:@45989` (inside the `Dest->Source Traffic` definition at `@39027`); the `Source->Dest` one at `:@36477` is `constant (0)`
- **Ours:** `sim/modules/apps/include/netlab/apps/config.hpp:202`; `src/config.cpp:862-863`
- **What differs:** The reference declares the two directions' interpacket time with DIFFERENT
  defaults; we have one `PhaseTraffic` type and give both `constant (0)`.
- **Observable:** Any phase with more than one packet per response and no explicit interpacket
  time: the reference paces the response packets a mean of 1 s apart and ours emits them at the
  same instant. A 5-packet response takes about 4 s there and 0 s here, which also moves the
  phase, task and application response times and the burstiness the transport sees.

### P5 — each extra response of a multi-response request is charged the PREVIOUS response's service time

- **Module:** apps
- **Status:** open, VERIFIED
- **Reference:** `gna_clsvr_mgr.pr.c:7232`, `:7239`, `:7252`, `:7276`
- **Ours:** `sim/modules/apps/src/clsvr.cpp:677`
- **What differs:** The reference computes the delay before the NEXT response from the size of the
  response it is sending now; we compute it from the size of the next response itself. With no
  `list of sizes` the sizes are equal and there is no difference.
- **Observable:** An email receive group of n mails with varying sizes gets its inter-response
  gaps shifted by one position -- the first gap proportional to mail 1 rather than mail 2. A
  Remote Login command's host-traffic response arrives `echo_size/speed` after the echo there and
  `host_size/speed` here. Changes `Client Email.Download Response Time` and `Client Remote
  Login.Response Time` whenever terminal and host sizes differ.

### P6 — a request scheduled exactly at the end of the application is lost; the reference re-orders the kill interrupt

- **Module:** apps
- **Status:** closed 2026-12-19, VERIFIED
- **Reference:** `gna_ftp_mgr.pr.c:327-328`; `gna_email_mgr.pr.c:320-321`, `:423-424`; `gna_print_mgr.pr.c:295-296`; `gna_rlogin_mgr.pr.c:531-532` -- all commented "so this ending interrupt occurs last". `gna_database_mgr.pr.c` deliberately does NOT.
- **Ours:** `sim/modules/apps/src/std_apps.cpp:366-371`, `:421-427`, `:451-456`, `:637-642`
- **What differs:** When the next request falls exactly on the end of the application, the
  reference cancels the pending end-of-application self interrupt and re-schedules it so the
  request is processed first. We only test `at <= end_` and schedule, so the end interrupt --
  scheduled earlier at the same instant -- is delivered first and the manager dies before
  spawning.
- **Observable:** With a constant interarrival that divides the application duration, the
  reference generates **one more** FTP session, email group, print job or telnet command per
  application instance: a deterministic off-by-one in session counts and in every `Client
  *.Traffic Sent` total. Our own `gna_profile_mgr` already implements the same trick
  (`src/profile.cpp:163-170`), which confirms our kernel's equal-time ordering behaves as the
  reference's does.
- **Closed:** `StdManager` and `TransactionMgr` both gained `schedule_next(at, code)` and
  `schedule_end()`, and the four `if (at <= end_)` / `if (at <= death_)` sites now go through
  them. `schedule_next` schedules unconditionally for `at < end_`, and at `at == end_` it also
  cancels and re-arms the ending interrupt, which is exactly the reference's sequence -- at equal
  time and the same source our event key makes insertion order decide, so a cancel-and-reinsert
  puts the kill last. The idiom is copied from our own `ProfileMgr::schedule_end`
  (`src/profile.cpp:135-138`), which already did this.
- **The asymmetry is deliberate and is pinned by a test.** `gna_database_mgr.pr.c` carries no such
  block -- `grep "this ending interrupt occurs last"` returns two hits in email, one in rlogin, one
  each in ftp and print, and **zero** in database -- so `Kind::Database` keeps the old
  `if (at <= death_)` line and the new case asserts it still produces 2 transactions where the
  others gained one. Measured: FTP 6 requests at a 20 s interarrival over a 100 s instance (was 5),
  Print 3 jobs at 50 s (was 2), Database still 2. Two assertions fail with the fix reverted.
  `netlab_apps_tests` is 1689 assertions in 82 cases.

### P7 — Client Http.Object Response Time is not dimensioned by object group

- **Module:** apps
- **Status:** open, VERIFIED
- **Reference:** `gna_http_cli.pr.c:953-980`, `:970`, `:974`
- **Ours:** `sim/modules/apps/src/http.cpp:53`
- **What differs:** The reference's annotation is `"<profile> / <application> [<object group
  name>]"` when the page row's group is not "Not Used", with the handle looked up per annotation
  in a per-module hash table. We register one handle per profile and application, ignoring the
  object group we do carry in the packet and in the manager (`src/http.cpp:259`).
- **Observable:** A page configured with `Object Group Name = images` on one row yields two
  separate series there and a single merged one here. The per-group response time a user reads is
  simply absent.

### P8 — the HTTP 1.1 idle timer is armed on every idle connection, not on the page's own

- **Module:** apps
- **Status:** open, VERIFIED for the code; PLAUSIBLE for the magnitude
- **Reference:** `gna_http_mgr.pr.c:985-994`, `:1843-1870`, `:1583-1591`
- **Ours:** `sim/modules/apps/src/http.cpp:500-507`
- **What differs:** The reference arms the expiry on the head of that one server's session list,
  touching at most two sessions -- the current one and, if different, the header page's -- and
  cancels a pending abort first. `HttpMgr::page_over` loops over every open non-busy connection
  and schedules an expiry for each.
- **Observable:** For a page whose rows point at different symbolic servers, the reference keeps
  the secondary connections open for the rest of the application and ours closes them one idle
  period after each page and re-opens them. For the single-server pages of all four shipped HTTP
  symbols both behave identically, which is why no current test sees it.

### P9 — Remote Login and Video draw their interarrival after the sizes; the reference draws it first

- **Module:** apps
- **Status:** open, VERIFIED
- **Reference:** `gna_rlogin_mgr.pr.c:480-482`; `gna_video_calling_mgr.pr.c:1252` then `:1260`
- **Ours:** `sim/modules/apps/src/std_apps.cpp:618-619`, `:638`; `src/media.cpp:641`, `:658`
- **What differs:** The order in which the distributions are sampled inside the same process is
  reversed. FTP and Database draw in the same order we do, so this is specific to these two
  models.
- **Observable:** For a given seed the nth command or frame gets the outcome the reference gave to
  its interarrival and the other way round, so no individual sample matches even when the
  distributions do. Statistically neutral; it matters only for sample-by-sample correspondence,
  and our RNG is per-process by design (see N6).

### P10 — the Packet Loss Robustness Factor 25.1 is attached to the wrong encoder scheme

- **Module:** apps
- **Status:** open, VERIFIED
- **Reference:** `application_config.pr.m:@153742` (the `All Schemes` symbol): `G.711` Bpl 4.3 at `@154258`, `G.711 App.I` Bpl 25.1 at `@154770`, `G.711 (silence)` default
- **Ours:** `sim/modules/apps/src/config.cpp:499-500`, pinned by `tests/test_config.cpp:94-98`
- **What differs:** We give 25.1 to `G.711 (silence)` and leave `G.711 App.I` at the default. The
  reference's scheme ORDER also differs -- grouped by codec rather than paired -- which only
  affects listing order, since lookup is by name.
- **Observable:** Only in the configuration table as parsed, written back and displayed: `bpl` is
  round-tripped but never read by the MOS model, so no simulated number changes today. It will the
  moment flow analysis or MOS uses it. **Our own test pins the wrong value**, so the test must
  change with the code.

### P11 — an inline object whose drawn size is zero or less is requested as 2 bytes there and 1 byte here

- **Module:** apps
- **Status:** open, VERIFIED -- low impact
- **Reference:** `gna_http_mgr.pr.c:622-625`
- **Ours:** `sim/modules/apps/src/http.cpp:413-415`; `src/common.cpp:173`
- **What differs:** An explicit 2-byte floor against our generic 1-byte packet floor.
- **Observable:** One byte per zero-sized object, reachable only with an `Object Size`
  distribution that can return 0.

### P12 — two statistic-registration differences a user sees in the results file

- **Module:** apps
- **Status:** open, VERIFIED
- **Reference:** `gna_ftp_cli.pr.c:573-588`; `gna_http_cli.pr.c:1179-1197`
- **Ours:** `sim/modules/apps/src/std_apps.cpp:102-111`; `src/http.cpp:54`
- **What differs:** All four FTP statistics are registered in EVERY FTP client, GET or PUT; we
  register only the response-time statistic matching the request direction. And `Downloaded
  Objects` is registered LOCAL ONLY there -- it is absent from the global list at `:1189-1197` --
  while we publish a global `HTTP.Downloaded Objects`.
- **Observable:** An FTP-GET-only scenario shows an empty `Client Ftp.Upload Response Time (sec)`
  series there and no such series here; and we publish a global statistic that does not exist in
  the reference at all.

### P13 — the Max Idle Period symbol None means constant (0.0), not "no distribution"

- **Module:** apps
- **Status:** open, VERIFIED
- **Reference:** `application_config.pr.m`, the `Max Idle Period` symbol map near `@69575`
- **Ours:** `sim/modules/apps/src/config.cpp:266`; `src/dist.cpp:19-21`; `src/http.cpp:501-502`
- **What differs:** The reference's symbol carries a real distribution whose outcome is 0. We
  write the literal `"None"`, `DistAttr::load` classifies it as absent, and `page_over` turns that
  into "never expire" -- the exact opposite.
- **Observable:** HTTP 1.1 with `Max Idle Period = None` closes the persistent connection
  immediately after each page there and keeps it open for the whole application here. Not
  reachable from the shipped symbols, since only the HTTP 1.0 symbol sets `None` and the idle
  timer is 1.1-only in both, so it needs a hand-written definition to show.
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
- **Status:** closed 2026-12-19, VERIFIED
- **Reference:** `bgp.pr.c:2567-2678` (the function; machine-checked to contain no write to
  `withdrawn_route_list_ptr` -- only `op_prg_list_size` and `op_prg_list_access`), `:2930-2934`
  (the purge and its comment), `bgp_support.ex.c:1536-1540` (the cancel-vs-reset comment),
  `:1413-1428` (the element it creates for a prefix that has none)
- **Ours:** `sim/modules/bgp/src/speaker_core.cpp:116`, `:124`, `:155`, `src/bgp_proc.cpp:504`
- **What differs:** The reference never removes an element from that list, and says so twice in
  comments: the purge "should happen for all withdrawn routes, even if they did not make it to the
  local RIB (but made it into the MRAI delayed hash for this connection)". Ours keeps only
  prefixes whose Loc-RIB entry existed and belonged to the withdrawing peer.
- **Observable:** For a prefix that was not the Loc-RIB best from that peer, the reference still
  purges that peer's MRAI -- dropping a held advertisement and, where there is no entry, creating
  one -- so the next advertisement is delayed by a full MRAI, 30 s by default. Ours can advertise
  immediately. Where no withdrawn prefix was best, ours skips propagation entirely.
- **Closed:** `unfeasible_routes_process` no longer builds `really_gone`; the list it is handed is
  the list it leaves. The striking part is that the rest of our implementation was already right
  and already said so: `new_routes_propagate` carries the comment "The MRAI store is purged with
  the WHOLE list first" and then prunes per connection, exactly as the reference does -- it was
  simply being handed a list pruned one frame up. The two halves of the module contradicted each
  other, the same shape as finding F3 in framerelay.
- **Tests:** two existing assertions encoded the defect (`test_speaker.cpp:179` `unknown.empty()`
  and `:194` `withdrawn.empty()`) and now assert `size() == 1`. A new case drives the real pair --
  `unfeasible_routes_process` then `new_routes_propagate`, which is how a child report arrives at
  `bgp_proc.cpp:496-506` -- for a prefix that never was the Loc-RIB best, and asserts an MRAI
  element is left behind while nothing is advertised. With the fix reverted it fails at
  `withdrawn.size() == 1`. `netlab_bgp_tests` is 21996 assertions in 189 cases.
- **`bgp_proc.cpp:504` is left as written.** `if (n == 0 && withdrawn.empty()) return;` now stops
  short-circuiting a real withdrawal, which is the reference's behaviour -- the per-connection
  prune inside `new_routes_propagate` is what decides whether an UPDATE actually goes out. It
  still short-circuits a genuinely empty report. The behaviour change is load-bearing and does not
  appear in the diff.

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

