# `mpls` — MPLS with LDP, CR-LDP and RSVP-TE

Library `netlab_mpls`, namespace `netlab::mpls`, module `sim/modules/mpls`.

The MPLS forwarding plane (the label information base, the label stack and the push/pop/swap
arithmetic), the label-distribution protocols (plain LDP, CR-LDP and RSVP-TE) and the
traffic-engineering machinery around them: FEC classification, traffic trunks, constrained
routing, admission control, bypass-tunnel protection and the EXP/PHB mapping.

The behaviour specification is [`spec-mpls.md`](spec-mpls.md), written from a clean-room study of
the real OPNET 14.5 standard model library. Every section number quoted below is a section of
that spec. Nothing here is copied from OPNET sources, headers, model files or documentation: what
is reproduced verbatim is the vocabulary — state, attribute, statistic, field, ICI and constant
names, and the three discard-reason strings that appear in IP's drop accounting — because a
results comparison is meaningless without it.

Clean-room check used while building this module: every single-line string literal of five or
more words in the module's sources was searched for verbatim in the reference install, and an
8-gram comparison was run over all of the module's code, comments and this document against the
reference `mpls/`, `rsvp/` and `include/` sources. The nine literal hits are statistic names, two
simulation-attribute names and the one discard-reason string that appears in IP's drop
accounting; the twenty 8-gram hits are runs of enumerator names. All of them are the intentional
1:1 vocabulary. There is no prose, code or comment overlap, and no OPNET text, code or file is in
the repository.

## What is a process and what is not

Eight of the pieces are process models and live on `netlab::process` as FSM data tables whose
executives and conditions are bound by name:

| Process model | Role |
|---|---|
| `mpls_mgr` (`MplsMgr`) | the root MPLS process: owns the label spaces, performs push/pop/swap, writes the LSP statistics, parses the static LSPs and starts the signalling protocol (spec 3) |
| `mpls_ldp_mgr` (`MplsLdpMgr`) | the LDP/CR-LDP manager: discovery, sessions, per-LSP children, the hello-adjacency and LSP tables (spec 7) |
| `mpls_discovery_mgr` (`MplsDiscoveryMgr`) | link and targeted hellos (spec 8) |
| `mpls_session_mgr` (`MplsSessionMgr`) | the LDP session state machine (spec 9) |
| `mpls_lsp_mgr` (`MplsLspMgr`) | downstream-on-demand label distribution for one CR-LSP (spec 10) |
| `mpls_ldp_topo` (`MplsLdpTopo`) | topology-driven LDP for IGP prefixes (spec 11) |
| `rsvp` (`Rsvp`) | RSVP and RSVP-TE: path and resv state, admission control, refresh, LSP setup (spec 13, 15) |
| `mpls_config` (`MplsConfig`) | the `MPLS_Config` utility node's single module (spec 18.1) |

Everything else is support code the processes own: the label information base, the FEC-name
producers, the traffic trunks, the EXP/PHB maps, the path objects, CSPF and the log writers.

## Headers

| Header | Contents |
|---|---|
| `types.hpp` | the label values, FEC sentinels, trunk defaults, LSP weights, enumerations and interrupt codes of spec 2 |
| `fec.hpp` | the seven-tuple FEC name, the topology-LDP name producer, traffic profiles, policy actions and the dual token bucket (spec 5) |
| `exp_phb.hpp` | the standard and configured EXP↔PHB and EXP↔drop-precedence maps (spec 21.2) |
| `lib.hpp` | the label space: FTN, ILM, NHLFE table, allocation, the two selectors, TE bindings, the registered-LSP registry and the failure/recovery weight flip (spec 4, 5.3) |
| `shim.hpp` | the label stack as it travels in the IP datagram's shim-header field (spec 4.4) |
| `forward.hpp` | the forwarding decision and the three label operations (spec 3.3–3.5, 22.3) |
| `node.hpp` | what a node's MPLS processes share, including the per-interface TE bandwidth counter and the `Maximum Reservable BW` resolver (spec 15.6) |
| `path.hpp` | LSP path objects, constraints, configured routes, resource classes, the scenario-wide path list and the signalling-protocol choice (spec 6, 16) |
| `cspf.hpp` | the TE link view, the six constraint types and the constrained shortest path (spec 16) |
| `ldp.hpp` | the `ldp_pdu` format, every message type, TLV code point and status code, the per-message sizes, the adjacency table and the role rule (spec 7–12) |
| `rsvp.hpp` | the `rsvp` format, every object, the size arithmetic and the fast-reroute session flags (spec 14, 22.2) |
| `codec.hpp` | the key/value codec the two protocols' structure fields are carried in |
| `attributes.hpp` | every attribute name, symbol and default of spec 18 |
| `stats.hpp` | the sixteen object-statistic and fifteen RSVP statistic names, and the per-LSP handle table (spec 19) |
| `log.hpp` | the log handles, their limits, every notification writer and the ODB trace labels (spec 20) |
| `processes.hpp` | the eight process models, their parent-to-child memory blocks and the per-node setup |

## The forwarding plane in one page

* A labelled packet is an IP datagram whose `MPLS Shim Header` field is set; the field is four
  bytes per label-stack entry, so its declared size is the specification's 32 bits per label, and
  it is recomputed on every push, pop and swap rather than incrementally adjusted.
* MPLS is **called** by IP, not interrupted: `ip_dispatch`'s equivalent invokes the manager
  synchronously with an `InvokeInfo` block and MPLS hands a packet back by delivering it to IP's
  own input stream (spec 1.2). `test_invoke.cpp` drives exactly that on a real network.
* The FEC is classified by IP, not by MPLS: the manager reads the FEC *name* out of the routing
  record. There is no longest-prefix FEC match anywhere; a FEC is a string matched by equality.
* Penultimate-hop popping is "the NHLFE's outgoing label is 3". There is no PHP flag.
* An unknown top label is popped, not dropped, as long as at least two entries remain.
* The TTL rules of spec 3.4 are reproduced exactly, including the two that surprise: a pop that
  empties the stack decrements **nothing** and writes the label's undecremented TTL into the IP
  header, and a packet whose last label had TTL 1 is still dropped although the stack was about
  to empty.
* Load balancing happens only at the ingress: the FTN lookup runs the weighted selector (one
  uniform draw per packet from the forwarding process's own stream), the ILM lookup the simple
  one, which takes the **tail** of the NHLFE list.

## Determinism

* Every string-keyed table is an ordered map: the FTN, the five-key adjacency table, the LSP
  table, the bypass-tunnel table and the pending label-request queue. The label free list is a
  FIFO deque and the ILM and NHLFE tables are dense vectors.
* The two random draws are pinned where spec 24.5 asks: the weighted NHLFE selector takes its
  uniform from the calling process (so the sequence depends only on how many packets that node
  forwarded), and the RSVP refresh jitter is one draw per node at a fixed point in the
  initialisation order.
* CSPF relaxes an ordered adjacency map, so the path chosen among equal-cost ones is a pure
  function of the graph's contents.
* `test_determinism.cpp` runs a five-node chain with discovery, keepalives and one signalled LSP
  and asserts a byte-identical digest of every label space, adjacency table, message count and
  RSVP state list for 1/2/4 partitions × 1/2/4/8 threads, under CR-LDP and under RSVP-TE.

## Deliberate divergences from the reference model

Each is a defect of the original that this implementation repairs; the specification records the
original behaviour in the section named.

| Spec | What the reference model does | What we do |
|---|---|---|
| 4.2 | `mpls_label_free` releases the ILM entry's NHLFE-binding list and the reuse branch never recreates it, so the next bind operates on a null list | the binding list is recreated when a label is reused, and acceptance test 3 asserts it |
| 3.3, 23.39 | writes the label operation into the shared NHLFE record | the operation is per-packet forwarding state; observably identical because the invocation is synchronous |
| 3.4 rule 6 | frees the label-stack entry on a TTL drop and then re-reads the freed memory in the common post-switch test | the drop decision is reached by construction |
| 15.6 | the `Maximum Reservable BW` warning compares the absolute bit rate against the bare number 75, so it fires on essentially every RSVP-enabled gateway interface | the intended comparison, on the percentage |
| 11.7 | overwrites the next hop's interface index with the LDP-bind marker and loses it, making the mark irreversible | `NextHop::ldp_bound_iface` keeps it, so `Fib::ldp_bind_clear` can undo the mark |
| 12.1 | carries the TLV payloads as a pointer in a structure field | the payloads are an encoded key/value string, because a pointer value may never influence a result and a packet may cross a partition. The field's declared **size** still comes from the constant table, so every size assertion is unaffected |
| 6.2 | ends the simulation when a node in an LSP's hop list cannot find itself | a recoverable configuration error |
| 9.5 | the session child reads its parent's state variable by name | the handle travels in the parent-to-child memory block |
| 22.2, 26.11 | reads the LSP's protection scheme only when the session has an LSP identifier but tests it unconditionally | both values are initialised to `None` / `NA` |

Two divergences are not repairs but limits of what exists yet, and are listed under open items:
the LDP transport and the TE bandwidth counter's home.

## Spec corrections made while building this

* **Acceptance test 30's attempt count.** Section 15.9's own arithmetic gives **seven** setup
  attempts for three configured routes with `max_attempts` 2, not six: the third attempt of the
  second round schedules one more before the attempt count reaches zero. The specification's
  acceptance test said six; it now says seven and shows the schedule.
* **Acceptance test 6's wording.** The test says "the entry below it still 12" for a three-label
  stack popped once. That is right, but it is worth saying why: the pop writes the *popped*
  entry's undecremented TTL into the new top and decrements that once, and never touches the
  entries below it. The specification now says so.

## Tests

`netlab_mpls_tests`, 112 cases. The acceptance tests of spec 25 are named after their numbers:

| Tests | File |
|---|---|
| 1, 2, 3, 13, 14, 34 | `test_lib.cpp` |
| 4, 5 | `test_fec.cpp` |
| 6, 7, 8, 9, 10, 11, 12 | `test_forward.cpp` |
| 15, 16, 17, 18, 20, 21 | `test_ldp.cpp` |
| 19, 22, 23, 24, 25 | `test_processes.cpp` |
| 26, 27, 29, 30, 31, 36 | `test_rsvp_proc.cpp` |
| 28 | `test_rsvp_msg.cpp` |
| 32, 33 | `test_protection.cpp` |
| 35, 37 | `test_attributes.cpp` |
| — | `test_determinism.cpp`, `test_invoke.cpp` |

Tests 38 to 40 are reference comparisons against a captured `opnet.ref`, which does not exist
yet (see `sim/HANDOFF.md`); they are listed as open items below.

## Open items

* **The LDP transport is streams, not TPAL.** The reference LDP children speak to the
  transport-adaptation layer, which owns the UDP (discovery) and TCP (session) connections on
  port 646. Every send here is an ordinary `op_pk_send` on the stream towards the peer's LDP
  module and every arrival an ordinary stream interrupt, which keeps the protocol's own shape
  (one connection per adjacency, picked by the adjacency's interface, which is what the
  reference's `session_ici_ptr` picks) but models no transport delay, no TCP flow control and no
  connection failure. Binding it to `sim/modules/tcp`'s `TcpApi` and the UDP equivalent is the
  next step; the session cookie's analogue is already in place.
* **The TE bandwidth counter lives here, not in `ip`.** Spec 24.2 item 4 says it belongs in the
  ip module because `ip_dispatch` also reads the available bandwidth. `TeResources` in
  `node.hpp` is the whole of it — a scalar per interface with the two configured limits — and
  moving it is a mechanical change once a caller in `ip` needs it.
* **The CSPF graph is this module's.** Spec 16.3 says the graph is the OSPF process's `CSPF
  Graph` registry attribute, with IS-IS TE preferred when both exist. There is no `ospf` module
  yet, so `CspfGraph` lives here and a node whose graph is empty behaves exactly like the node
  with neither IGP that the specification describes. When `ospf` arrives, the graph should move
  and `cspf.hpp` keep only the constraint vocabulary.
* **Fast reroute is modelled at the data plane, not at the signalling plane.** The point of local
  repair, the bypass-tunnel NHLFE and the label rewrite of spec 22.3 are implemented and tested;
  `rsvp_handle_local_protection_request` — walking the record-route object to find the next and
  next-next hop, picking a configured bypass, checking its bandwidth and its egress's label
  space, and triggering its signalling — is not, so a bypass must be configured into the NHLFE
  rather than discovered. The six log messages the failed checks write exist.
* **The `MPLS_Config` node's parse is not modelled.** Spec 26.18 records that the utility node's
  process model has no generated C in the extracted library, so how it parses the FEC
  specifications, the traffic-trunk profiles and the EXP maps is unknown. `MplsConfigData` holds
  the parsed form and publishes it in the registry; a scenario fills it directly.
* **BGP/MPLS VPNs, MPLS over ATM and Frame Relay, 6PE beyond the bottom-label push, and the
  DiffServ-TE class types are out of scope**, as spec 26 items 15 to 20 say. The VPN hooks on the
  forwarding path (`vpn_packet_process`, `egress_pe_lookup`) are host callbacks that default to
  "not a VPN packet".
* **The flow statistics are names, not writers.** Of the sixteen object statistics, the four
  `LSP.Traffic *` rates, `LSP.Delay (seconds)`, the setup, recovery and reroute times are
  written; `LSP.Utilization`, the six `Flows.*` and `Flows.Throughput (bits/sec)` are registered
  but never sampled, because spec 26.14 could not establish their sampling rules.
* **Acceptance tests 38 to 40 need a reference capture.** They compare aggregates against a
  captured `opnet.ref`, and the validate module has none yet.
* **Label withdrawal, loop detection and the Address messages are absent by design**, as spec 23
  items 12, 13 and 21 record: the reference model does not implement them either, and the
  consequence — the model's LDP converges faster than real LDP — is reproduced rather than fixed.
