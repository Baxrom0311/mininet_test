# `bgp` — BGP-4

Library `netlab_bgp`, namespace `netlab::bgp`, module `sim/modules/bgp`.

> **The reference's source was read against this module on 2026-12-18**, the day the
> clean-room rule was lifted, and it produced four recorded disagreements: B1-B4 in
> [`reference-findings.md`](reference-findings.md). That register is machine-checked and can
> only shrink. Anything there not marked VERIFIED is one reading's claim -- read both cited
> sides before acting on it.

The behaviour specification is [`spec-bgp.md`](spec-bgp.md), written from a clean-room study of
the real OPNET 14.5 standard model library and independently fact-checked. Every section number
quoted below is a section of that spec. Nothing here is copied from OPNET sources, headers, model
files or documentation; the identifier names (states, events, attributes, statistics, packet
fields, constants) are kept verbatim because the interface we have to reproduce *is* those names.

## What is a process and what is not

| Process model | Role |
|---|---|
| `bgp` (`Bgp`) | the speaker / manager, one per node: 12 states, 25 transitions (spec 3). It owns the Loc-RIB, the connection list, the statistics, the attribute parsing, the `network` statements, the redistribution, the decision process and the demultiplexing of received TCP data to the right child |
| `bgp_conn` (`BgpConn`) | one dynamic child per configured neighbour: 7 states, 17 transitions (spec 4). It owns the per-peer FSM, the four timers, the TCP connection, the Adj-RIB-In and the Adj-RIB-Out |

There is **no** per-route, per-prefix or per-address-family process, and BGP has **no ICI format of
its own** (spec 1.2): the parent and the child share one mutable `ConnInfo`, and a message hand-off
is a plain `IntrptInfo` passed as argument memory.

Everything that is *not* a process is a free function over plain data, which is how the reference
keeps it too (spec 19.7) and what lets the acceptance tests of spec 20 drive the export pipeline,
the import path, the decision process and the batching rules without building a network.

## Headers

| Header | Contents |
|---|---|
| `constants.hpp` | the interrupt codes, sentinels, well-known communities, address-family index, every enumeration with its ordinals, the per-family connection flags, the attribute bit sizes, the MRAI key sizes, the four format names, and `Deviations` — the compatibility switch of spec 18.6 |
| `formats.hpp` | the four packet formats field by field, the message builders, and the UPDATE payload with its encoding into the packet's own field |
| `attrs.hpp` | `Addr`, `MpPrefix`, `PathSegment`, `PathAttrs`, the communities, the multiprotocol translation of 7.4.3 and the whole bit-size accounting of 7.4.2 |
| `rib.hpp` | `RteEntry` and `RteTable`: the prefix-sorted arrays with binary search and the Loc-RIB-only convergence triggers |
| `decision.hpp` | the pairwise comparator in the reference's exact order, with `best_rte_find_explained` naming the deciding step |
| `policy.hpp` | the one filter entry point, the well-known-community block, BGP's AS-path and community lists, and the match/alter callbacks it registers with `netlab_rtesupport`'s policy engine |
| `session.hpp` | `ConnInfo`, `LocalSystemInfo` and the MRAI delay store |
| `pipeline.hpp` | the export pipeline of 11.2, the batching of 9.12, the import path of 9.4–9.6, the speaker-side route processing of 9.7–9.11, the origination of 14 and the periodic scan of 12.4 |
| `config.hpp` | the attribute tree as plain structs, with every attribute name and decoded default of spec 15 |
| `stats.hpp` | the 11 local and 2 global registrations, the four renamed per-type indices and the 1-then-0 pulse |
| `processes.hpp` | the two process models, `BgpSetup` (the configuration seam) and `SpeakerRuntime` |

## The compatibility switch

Spec 18.6 asks for one switch that selects the reference's arithmetic and control flow where it
differs from the intent. `Deviations` is that switch, per node:

| Flag | Spec | Default | What the reference does |
|---|---|---|---|
| `med_size_guarded_by_local_pref` | 18.2 row 17 | off | charges the MED's 56 bits whenever LOCAL_PREF is set and never otherwise, because the guard tests the wrong field |
| `ext_comm_size_uses_std_count` | 18.2 row 18 | off | sizes the extended communities by the count of *standard* ones |
| `igp_metric_skips_bgp_recursion` | 18.4 row 37 | off | writes the "is this a BGP route" test with `\|\|`, which is always true, so the one-level recursion is dead code |
| `as_path_match_head_segment_only` | 18.5 row 43 | **on** | returns from inside the first loop iteration, so the positional AS-path conditions only ever see the head segment |
| `allow_as_in_disables_all_checks` | 18.5 row 46 | **on** | lets `allow-as-in` disable the originator-id and cluster-list loop checks too |

The last two are protocol-visible, so they default to the reference's behaviour, which is what
spec 18.6 prescribes while validation against the reference simulator is the acceptance criterion.
`Deviations::opnet_bug_compat()` turns all five on. Every affected test asserts both positions.

## Adaptations to the surrounding modules

Each of these is a difference between our framework and the reference's, not a behaviour choice.

| What | Why |
|---|---|
| `Marker` and the NOTIFICATION `Data` field are fixed-width `Bytes` fields | they are `information` / wide-integer fields in the reference: they occupy bits (128 and 152) and are never read or written. `Bytes` is the only kind of our format layer that can be that wide |
| `My Autonomous System` and `BGP Identifier` are declared **unsigned** | they carry an AS number up to 65535 and a whole IPv4 address. The reference decodes both slots as "signed, big endian", which cannot represent either value — an AS above 32767 and any identifier above 127.255.255.255 wrap there. Our widths are the reference's; only the sign differs, and nothing in either model reads these fields as negative |
| `Withdrawn Routes` and `Path Attributes` are 0-bit pseudo fields, and `NLR Information` is a **variable-length `Bytes` field holding the whole `UpdatePayload` encoded** | they carry C data, not bits. The reference registers a copy and a destroy procedure on each of its three `structure` fields, so OPNET's own `op_pk_destroy` frees them; our packet module has no such hook for a pointer field, and an owning pointer leaks whenever a message is destroyed by something that is not BGP — a datagram dropped by the network, a reset transport, a teardown. Encoding the payload into a field the packet owns reproduces the reference's ownership exactly: copying the packet copies the payload, destroying it frees it. The encoding is module-internal and costs no modelled bits, because the UPDATE's size comes from the formula of spec 7.4.2. One consequence: the UPDATE format is no longer fixed-width, so its charged 184 bits is the sum of its declared field widths rather than `Format::fixed_bits()` |
| the UPDATE's size is installed with `op_pk_total_size_set` | our `op_pk_bulk_size_set` *replaces* a packet's own size, while the reference's *adds* to the field sizes. The number is the same either way: `184 + update_size_bits(...)` |
| the failure and recovery interrupts are declared "local only" on the module and switched **off** in `Init` | our failure interrupts are filtered by that module attribute before they are posted, so the reference's `op_intrpt_enable` pair at the end of `Create_Connection` becomes the matching enable |
| a child learns an accepted inbound connection's transport key from the passive open | the open indication only names the connection id, and our TCP commands need the key as well. The accepted connection *is* the listening TCB, so it carries the passive open's key |
| `BgpSetup::interfaces` carries each interface's address and prefix length | spec 6.4's "the local address the transport chose" is, in a correctly configured node, this node's own address on the network that reaches the peer; our `TcpApi` has no local-address query |

## Determinism

* The RIBs are prefix-sorted arrays (spec 9.2) and the initial table dump walks the Loc-RIB
  **backwards** (7.4.1), so the UPDATE order — and therefore every peer's decision outcome — is a
  pure function of the contents.
* The connection list is kept in configuration order, which is what decides which duplicate
  connection the collision search returns and the order in which propagation and the replacement
  search visit peers (19.6).
* The MRAI delay store is a `std::map` keyed by the prefix, so the expiry order is fixed. No
  `unordered_*` container is iterated anywhere in the module.
* Both jitters — KeepAlive's `1 − U(0, 0.25)` and MRAI's `+U(0, 0.001)` — draw from the owning
  process's own RNG stream, so the draw sequence does not depend on which thread ran.
* Acceptance test 73 runs a four-router, three-AS scenario with a route reflector for
  1/2/4 partitions × 1/2/4/8 threads and asserts one digest over every Loc-RIB, every connection
  state and every statistic sample. Acceptance test 74 asserts that 20 seeds converge on the same
  tables.

## Deliberate divergences from the reference

Besides the five flags above, two things the reference does are *not* reproduced, because they are
defects with no observable protocol effect:

* spec 9.7's `op_prg_list_remove(list, count_i)` loop indexes with an increasing counter while
  removing elements, which would visit every other element of a longer list. We drain from the
  head, which is the same for a list whose size equals the counter and is not fragile.
* spec 10.5 reads `d2` after assigning it only when `d1` is finite and relies on C's `&&`
  short-circuit. We initialise it to infinity.

One structural divergence remains, with no protocol effect:

* the reference schedules **one MRAI send event per route** -- `bgp_support_mrai_delayed_process`
  takes the element as its argument and invokes the child for that single route. Ours schedules
  one procedure call per deadline, and the child drains every due route in prefix order when it
  runs. Each due route still becomes its own UPDATE at the same simulated time, in a fixed order;
  only the number of kernel events differs. Both ends of the MRAI contract -- the deadline reset
  as a route leaves and the replace-not-queue hold -- are reproduced exactly, and so is the
  callback's first line: the child is invoked only while the connection is `Established`.

## Tests

`netlab_bgp_tests`, 188 cases. Every acceptance test of spec 20 has one except test 75, the
run against the real simulator (an open item).

| File | Covers |
|---|---|
| `test_attrs.cpp` | spec 8 and 7.4.2; acceptance tests 9–12, 37, 38, 44, 56 |
| `test_formats.cpp` | spec 7; acceptance tests 5–8, 13, 77 |
| `test_rib.cpp` | spec 9.1–9.3, 9.8, 9.11 |
| `test_decision.cpp` | spec 10; acceptance tests 30–34 |
| `test_policy.cpp` | spec 13; acceptance tests 51–56 |
| `test_stats.cpp` | spec 16; acceptance tests 69–71, 54 |
| `test_config.cpp` | spec 15; acceptance test 21 |
| `test_export.cpp` | spec 11.2, 9.12, 7.4.1; acceptance tests 22, 29, 39–40, 45–50, 53, 76, 77 |
| `test_import.cpp` | spec 9.4–9.6, 4.4, 5.4; acceptance tests 15–17, 41–43 |
| `test_speaker.cpp` | spec 9.7–9.11, 12.4, 14; acceptance tests 35, 36, 57–62, 68, 72 |
| `test_fsm.cpp` | spec 3.2, 4.2; acceptance tests 1–4 |
| `test_session.cpp` | session establishment on the real FSMs over the real TCP module; acceptance tests 19, 23–26, 28 |
| `test_network.cpp` | real topologies, teardown and determinism; acceptance tests 63–65, 67, 73, 74 |

The network tests put two or more real speakers on the real `tcp` module with a minimal IP relay
(see the open items). Everything above the transport — both FSMs, the timers, the collision
resolution, the import and export pipelines and the statistics — is the real thing.

## Corrections this module made to `spec-bgp.md`

Nine of them. Each one was checked against the reference model (read-only) before the spec was
changed; the details are in the spec's own fact-check record.

1. **4.4 / 7.5.1 / 18.3 row 20** — `connect_retry_count = 0` is the *first* statement of `IDLE`'s
   enter executives, which makes the `MAX_RETRY_COUNT_REACHED` branch below it unreachable. A
   retry-cap give-up therefore records `Tcp_Abort`, never `Max_Retries`, and *does* arm the
   Restart timer when this node opened actively — so the session does **not** stay in `IDLE` for
   good. Acceptance test 19's expectations were corrected with it.
2. **3.2 / 3.7** — `Active`'s *exit* executives are where the speaker processes a child's parked
   withdrawal list: a child whose hold timer expired pokes the parent with a process interrupt
   whose code is the calling peer id, and the parent runs the unfeasible-route processing and the
   propagation there. The spec showed that transition with no action and did not describe
   `Active`'s executives at all.
3. **3.7** — the child is reaped when it is IDLE *and* its error code is `Cease`, and the
   catch-all teardown branch records `Cease` as well, so an AS mismatch or a peer reset reaps the
   child too — not only collision resolution.
4. **7.3** — the two OPEN fields that carry unsigned quantities cannot hold them in the decoded
   signed slots (above).
5. **20.3 test 19** — the four opens are spaced by the ConnectRetry period *plus* the transport's
   own give-up time, not by the ConnectRetry period alone.
6. **20.4 test 24** — a collision produces **two** NOTIFICATIONs with error code 8, one per end:
   both nodes resolve their own duplicate pair and both close the same connection, the one the
   router with the smaller BGP identifier opened.
7. **4.15** — a NOTIFICATION received in `ESTABLISHED` is freed in that state's exit executives
   like every other message: the stream branch's destroy call is unconditional. The draft said it
   was freed later in `IDLE`'s exit executives, which could not work because the next invocation
   carries different argument memory.
8. **12.4** — the periodic scan's neighbour revival carries two guards the draft did not have:
   it re-connects an Idle session **only from the initiating side**, and it revives nothing at all
   while the node is in `Node failure`. Its metric part runs first and propagates the changed
   `network` routes with the redistributed peer id (−2), on the grounds that the scan is a
   narrower case of redistribution and feeds its routes in the same way.
9. **9.11 / 9.12** — `bgp_new_routes_propagate` was one sentence in the draft ("walks every other
   connection") and `bgp_support_unreachable_routes_list_prune` was absent. Both are now in the
   spec in full. Two things follow that the one-liner hid: the source-peer skip is **per route**,
   so a replacement route another peer advertised *is* sent back to the peer whose own route went
   away; and each peer's withdrawal list is pruned to the prefixes its own Adj-RIB-Out holds
   **from the withdrawing peer**, with each survivor's MRAI deadline pushed out a full interval.
   A per-connection skip, or an unpruned list, both produce wire traffic the reference never
   sends. `bgp_support_mrai_delayed_rtes_purge` is in the spec in full too (new §5.5a): besides
   dropping a held advertisement it **creates** an MRAI entry for a withdrawn prefix the peer
   never had, so that prefix's first later advertisement to that peer is delayed by a full
   interval. `bgp_support_mrai_delayed_process` is in the spec too: a delayed route that goes out
   pushes its own deadline to `now + MRAI + jitter`, which our port was missing -- without it one
   extra UPDATE per prefix escapes the rate limit. And §9.11 now carries the replacement path's
   three-way install choice: an eBGP route replaced by another eBGP route is **one** IP update,
   not a withdrawal and an install, because only a change of admin distance changes IP's protocol
   id. Our port also had a next-hop reachability gate in the replacement search that the
   reference does not have -- that path never runs `route_select`, so the synchronisation gate
   gets no say and an unresolvable replacement is installed. Both are now as the reference has
   them.

### Bugs the fidelity re-read found in our own port

These were our mistakes, not the spec's. Each one is now a test that fails without the fix, with
two exceptions noted where they appear: the quadratic paths are pinned by equivalence tests rather
than by timing, and the `BGP_START` boundary cannot be reached through the test harness, because a
recovery interrupt posted at exactly the start time always loses the event-order tie to the
`BGPC_PROCESS_START` self interrupt scheduled during Init.

* **The decision comparator was called with its arguments swapped.** Its fall-through returns
  "the first one", so it is not antisymmetric, and the spec says so. Both of our callers put the
  newcomer first and acted on `Better::A`, which made a complete tie evict the incumbent: a
  churned route, a convergence event and an UPDATE the reference never sends. The incumbent is
  now the first argument in both, and the newcomer wins only on an explicit `Better::B`.
* **A delayed route did not restart its own MRAI interval** (above), so one extra UPDATE per
  prefix escaped the rate limit.
* **The withdrawal replacement always did a delete-and-add** where the reference updates in
  place whenever the admin distance is unchanged, and it filtered candidates by next-hop
  reachability, which the reference does not do on that path.
* **Export step 13 compared the copy with the original** instead of tracking the reference's
  `is_edited` flag, so an edit that changed nothing made us share an entry the reference copies.
* **The MRAI send callback invoked the child whatever state it was in**, where spec 5.5's
  callback returns at once unless the connection is `Established`. A deadline that fell while the
  session was down therefore delivered a bare procedure interrupt to `CONNECT`, `ACTIVE`,
  `OPEN_SENT` or `OPEN_CONFIRM`, none of which has a transition for one: the FSM recorded
  "no transition for this interrupt" *after* the exit executives had already stopped the
  ConnectRetry timer, so the connection stayed in `ACTIVE` for ever with no timer armed and the
  session was dead even if the link came back. The held route needs no event anyway -- a session
  that comes up again dumps the whole Loc-RIB from scratch.
* **An UPDATE's payload was an owning raw pointer in a packet field**, so every UPDATE that was
  destroyed by anything other than a BGP process -- a datagram the network dropped, a message
  handed to a transport whose TCB had already gone -- leaked its prefixes and path attributes.
  The payload now rides in a `Bytes` field the packet owns (see the adaptation table), which is
  what the reference's registered destroy procedure does. A connection also records
  `transport_gone` once BGP knows its transport is closed, aborted or closed by BGP itself, and
  an UPDATE built for such a connection is destroyed after its statistics are written instead of
  being handed to a transport that cannot carry it.
* **`install_route` took IP's route protocol from the advertising AS** while every
  add / update / delete decision is taken on the administrative distance. The two disagree for a
  confederation-eBGP route -- a member AS with the *iBGP* distance -- so a replacement added the
  new entry under one protocol and never withdrew the old one under the other: two FIB entries for
  one prefix, the stale one with a dead next hop. The reference derives the protocol from the
  distance in both halves of its IP update, which is the same quantity the decision uses.
* **The node-failure body did too little and ran too often.** The reference wraps it in
  `if (0.0 == failure_time)`; inside, it deletes every Loc-RIB route a peer advertised (out of IP
  as well), invokes only the children that are not already `Idle`, and clears every connection's
  Adj-RIB-In and Adj-RIB-Out. Ours kept the whole stale Loc-RIB across the outage and invoked
  every child. A second failure also rewrote `failure_time` and left the pending recovery-wait
  event armed, so that event pulled the speaker back to `Active` while the node was still down.
* **The recovery wait dropped the reference's 70 s IGP allowance**: it is
  `MAX(failure_time + router hold time, now + 70)`, so a node that failed at 100 s with the
  default 180 s hold and recovered at 400 s must wait until 470 s, not 400 s. Every measured
  post-recovery reconvergence time was wrong by up to 70 s.
* **The periodic scan's FIB-change early-out was dead code**: the only production caller passed
  the literal `true`, so a quiet network re-read every `network` route's metric and kept reviving
  Idle sessions every period. The guard now reads `ip::Fib::last_update()`, which is the
  reference's `ip_rte_table_ptr->last_update_time`.
* **Next-hop-self consulted the router-level attribute**, which the reference never reads, and the
  declared symbol map had `Disabled` and `Disable Inherited` exchanged. Resolution is per
  neighbour per family (any non-zero value, so `Disable Inherited` enables it), then the
  neighbour-level value (only `Enabled`), then off.
* **An accepted inbound connection took `conn_list.size()` as its peer id**, which is not
  monotonic because records are reaped, so two live connections could share an id -- and the id is
  the key for the child's report code, a route's owner stamp, the source-peer skip and the
  Adj-RIB-Out ownership test. Ids now come from the speaker's own counter, as the reference's do.
  The Idle twin is also reaped by identity rather than by its TCP connection id, which is -1 on a
  record whose own open never got a connection and would match the wrong record.
* **Collision resolution copied the neighbour AS number** where the reference copies the whole
  policy block -- per-family flags, weight, MRAI, filters, the VRF name, the route file, the hold
  and keepalive timers and the update source -- under the guard "the AS number is still the
  default", which is precisely how it tells that the copy has not been made yet. A surviving
  peer-initiated record therefore ran with default policy and timers.
* **`TcpConnStatus::FinReceived` was 5** where the reference aliases the TCP indication code, which
  is 9. Nothing depended on the value, but the recorded fact was wrong; the enum now takes every
  member from the `tcp` module's own constant, with static_asserts.
* **`BGP_START` accepted a recovery interrupt at exactly the start time**, where the reference
  requires strictly later.
* **A message that arrived while the node was down stayed queued on the stream.** The reference
  pulls it off, destroys it and writes the "packet being ignored" log entry; ours ignored the
  stream interrupt, so the packet was handed to the FSM as if it were fresh once the node was
  back, with the ICI of a connection that no longer existed. An IGP route indication in that state
  was ignored too, and its payload leaked.
* **`bgp_node_recovery_handle` was missing most of its body** (see below): it restarted every
  connection whatever state it was in, left the stale transport id and learned BGP identifier in
  place, never set `locally_initiated`, and poked the children with a scheduled process interrupt
  instead of invoking them inside the recovery-wait event.
* **Four route-table paths were quadratic** inside a single event: the initial table dump inserted
  every route at Adj-RIB-Out position 0 (1974 ms -> 131 ms for an 8000-prefix dump), the two
  hand-off drains erased the head of a vector per route (2222 ms -> 16 ms), and
  `all_exchanged_rte_withdraw` did it twice over (2491 ms -> 1 ms). All four are linear now, with
  the same contents and the same order.

### A "model limitation" that turned out to be ours

An earlier round of this module recorded, as the reference's behaviour, that a session can stay
down for good after a node failure: the original collision reaps each end's **configured** (locally
initiated) record (spec 3.7), so both ends hold only the record the *peer* opened; the catch-all
teardown branch of spec 4.4 arms no Restart timer for such a record; and the periodic scan
re-connects only from the initiating side (spec 12.4). The chain is real, but its conclusion was
not, because the port's `bgp_node_recovery_handle` was missing most of its body. The reference's
version walks the connection list and, for every connection **in `Idle`**, resets the transport
connection id and the learned BGP identifier and **sets `locally_initiated`** -- its own stated
reason being that a collision occurring afterwards would otherwise resolve against that record --
before invoking the child directly. With that, the recovered node's record opens actively and the
session comes back; the `3.8 a node failure ...` test now follows it all the way to a
re-established session with both prefixes back in the Loc-RIB.

Ours restarted every connection whatever state it was in, left the stale transport id and BGP
identifier in place, never set `locally_initiated`, and poked the children with a scheduled process
interrupt instead of invoking them inside the recovery-wait event.

## Open items

* **The full real stack is not wired up.** The network tests use a relay rather than the real
  `ip` module.

  The ICI mismatch this item used to blame was found to be both worse and different than recorded,
  and is now fixed (2026-12-17). It was not "`tcp` writes a string, `ip_encap` reads an integer":
  `ip_encap` has read either form all along. `tcp` and `udp` each declared the shared
  `inet_encap_req`/`inet_encap_ind` with a *different field list*, and each yielded silently to
  whichever was registered first, so the loser of that race wrote addresses into fields the
  registered format did not have and every write was discarded — in **both** orders. `tcp` now
  declares the reference's thirteen fields, identical to `udp`'s, and
  `netlab_format_agreement_tests` keeps them identical. See sim/docs/tcp.md.

  What remains before BGP can ride the real forwarding path is therefore not the ICI: it is
  wiring the harness to the real `ip` module and checking it end to end, which has not been done.
* **Route installation into IP is written but not exercised end to end.** `RouteApi` is attached
  when `BgpSetup::use_route_api` is set, and `install_route` maps the add/update/delete decision of
  spec 9.7 onto `install`/`withdraw` with the eBGP and iBGP route sources of 14.5, but every
  network test runs with the relay, so only the unit tests over the recorded `IpUpdate` sink cover
  it. The two additions spec 19.3 asks of `ip` — an owner query and a non-recursive least-cost
  query — are not needed by the default `Deviations`, which skips the dead recursion anyway.
* **BGP/MPLS VPNs (VPNv4), 6PE and VRFs are structural only** (spec 21.5). The AFI/SAFI handling,
  the MP_REACH/MP_UNREACH translation and the prefix sizes are implemented and tested; the VPN
  behaviour itself — route distinguishers, route targets, the PE-CE conversions, the LSP
  requirement — is not, and export step 1 only suppresses a non-VPNv4 prefix towards a VRF peer.
* **IPv6 is structural only.** The per-family prefix sizes, the mapped/compatible next-hop
  translation and the MP_* paths are implemented; a full IPv6 pass needs its own specification
  (spec 21.5).
* **Aggregation is not implemented**, deliberately: the reference has no `aggregate-address`, no
  AS_SET creation and no ATOMIC_AGGREGATE or AGGREGATOR (spec 12.3). The set-aware path-length and
  path-string functions *are* implemented, so an externally supplied path with a set works.
* **Graceful restart and route refresh do not exist** in the reference either (spec 18.5 rows 54
  and 55); the attribute tree accepts the `Graceful Restart` compound and ignores it.
* **`op_prg_gdf_read` is still unimplemented** in the `process` module, so an external-AS stub's
  route file arrives through `BgpSetup::route_file_lines` rather than from a file.
* **The log messages are kinds, not text.** `LogKind` names every writer of spec 17.2 and the
  module records one entry per event with a short diagnostic string of our own; the reference's
  message text is deliberately not reproduced, and the deferred aggregation of 17.3 is not
  implemented.
* **The convergence statistics are triggers, not series.** All four trigger sites of spec 9.8 fire
  and are counted, and the four statistic names of 16.3 are declared, but the series themselves are
  produced by the shared `oms_routing_convergence` package, which spec 21.1 item 5 never read.
* **Peer groups and attribute inheritance are configuration-time only** (spec 11.6). There is no
  peer-group object in the reference either; `Use Neighbor Group` and `Use Neighbor Template` are
  accepted and ignored, and a scenario that wants group semantics must expand the group into
  per-neighbour rows itself. `bgp_neighbor_policy_info_copy` *is* implemented, in the inbound-open
  path and in collision resolution, because those two sites need it.
* **Per-prefix administrative distances are not implemented** (spec 9.1's
  `bgp_per_prefix_distance_array`): a route takes the eBGP or iBGP administrative weight of its
  address family, and the per-prefix override's column names were never decoded.
* **The route-map configuration diagnostics of spec 13.9 are not wired.** The six writers are in
  `LogKind`, but the "an invalid combination is corrected, not rejected" behaviour and the
  substitute condition/operation it reports live in the shared policy engine's own
  `ConfigError` sink, which BGP does not translate into those log kinds yet.
* **Three cosmetic `op_*` gaps remain** in the `process` module (spec 19.5):
  `op_pk_format_print_proc_set` (a packet dump that shows an UPDATE's structure fields),
  `op_prg_log_handle_severity_set` (the configuration-error handle's explicit error severity) and
  `op_prg_log_entry_write_options` (the one summary entry written with no event, time or node).
* **An UPDATE lost in the network no longer leaks, but the packet layer still has no owning
  pointer field.** BGP's own payload is encoded into a `Bytes` field the packet owns, which solves
  it for this module; the general gap remains, and any other model that wants OPNET's
  `op_pk_nfd_set (pk, field, ptr, copy_proc, destroy_proc, size)` semantics -- a pointer field
  with a copy and a destroy procedure -- needs `packet` and the `op_pk_nfd_set_ptr` of `process`
  to grow them. Reported, not worked around here.
* **The reference comparison of spec 20.12 is not done.** No scenario of ours has been run inside
  the reference simulator yet (see `sim/HANDOFF.md`), so the four scenarios and their 20 seeds
  remain to be captured.

### `state_vars` describes our own state (2026-12-17)

This module's `FsmDef::state_vars` (and `temp_vars`) list the members its own classes declare, in
our names and our C++ types — not the reference's state-variable block, which is C in the
reference's header types and identifiers. `sim/CONTRACT.md`'s clean-room rule enumerates what may
be taken from the installation and a declaration is not on that list. The convention is in
`sim/docs/model-authoring.md`; the change and what it was measured against are in
`sim/docs/validation.md` section 28.
