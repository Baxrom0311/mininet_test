# `mpls` — MPLS with LDP, CR-LDP and RSVP-TE

> **Known disagreements with the reference live in [`reference-findings.md`](reference-findings.md).**
> An entry there is open until a pull request closes it, and a machine-checked test keeps the
> declared count honest. Anything this document says that the register contradicts, the register
> wins.

> **CSPF path selection is a permanent, deliberate deviation.** The reference picks at random among
> candidate paths (`ospf/cspf_support.ex.c:355`, a biased uniform draw); ours is a deterministic
> Dijkstra. Reproducing the draw would make a result depend on the partitioning, which
> `sim/CONTRACT.md` forbids. See M25. (The file is under `ospf/`, not `mpls/` -- there is no
> `mpls/cspf_support.ex.c`, and the register's M25 entry pointed at the wrong directory.)

> **Every ERO entry carries a LOOSE L bit**, including one built from a strict configured hop. That
> is the reference's own rule and not an approximation: its strict arm feeds the same insertion
> loop as its CSPF arms, and the loop writes `LOOSE_HOP` unconditionally, so that a downstream hop
> consults the routing table even when it already knows the next hop's address. See M18.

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
* No value that encodes the partitioning reaches a packet field, a statistic or a comparison. The
  LDP `Message Id` is the case to remember: the reference fills it from the packet id, whose high
  bits are the partition number, so this port uses the LDP manager's own per-node counter.
* The shared path list is **configuration and read-only during a run**. What each node learns
  about an LSP — active, failure time, setup stamp, the retry walk, its own recorded label — lives
  in that node's `NodeData::lsp_runtime`, keyed by the path object's id. The failure and recovery
  notifications are network-wide, so without this every node of the scenario writes the same
  words at the same instant on every partition thread.
* Simulated time that drives a timer is `SimTime`, not double seconds: the RSVP path, resv and
  blockade expiry times and the per-LSP stamps. A time carried in a packet ("MPLS Info") is an
  integer picosecond count, so the egress's delay sample does not depend on the absolute
  simulation time. Doubles that cross a TLV are written in the shortest round-tripping form.
* `test_determinism.cpp` runs a five-node chain with discovery, keepalives and one signalled LSP
  and asserts a byte-identical digest of every label space, adjacency table, message count, RSVP
  state list and per-node LSP runtime record for 1/2/4 partitions × 1/2/4/8 threads, under CR-LDP
  and under RSVP-TE, and once more with a node failure at 80 s and its recovery at 100 s.

## Deliberate divergences from the reference model

Each is a defect of the original that this implementation repairs; the specification records the
original behaviour in the section named.

| Spec | What the reference model does | What we do |
|---|---|---|
| 4.2 | *(not a divergence — corrected)* `mpls_label_free` releases the ILM entry's NHLFE-binding list and the reuse branch does not recreate it, but `mpls_nhlfe_bind` recreates it lazily on the next bind | the same: a reused label comes back with a usable binding list, and acceptance test 3 pins the parity |
| 3.3, 23.39 | writes the label operation into the shared NHLFE record | the operation is per-packet forwarding state; observably identical because the invocation is synchronous |
| 3.4 rule 6 | frees the label-stack entry on a TTL drop and then re-reads the freed memory in the common post-switch test | the drop decision is reached by construction |
| 15.6 | the `Maximum Reservable BW` warning compares the absolute bit rate against the bare number 75, so it fires on essentially every RSVP-enabled gateway interface | the intended comparison, on the percentage |
| 11.7 | overwrites the next hop's interface index with the LDP-bind marker and loses it, making the mark irreversible | `NextHop::ldp_bound_iface` keeps it, so `Fib::ldp_bind_clear` can undo the mark, and the marker is excluded from the hop's equality so an IGP refresh cannot append a duplicate hop |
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

* **Section 5.3 described the wrong function.** It quoted `mpls_support_new_ftn_add` (the
  IGP-shortcut path) and concluded that a global label space builds exactly one FTN mapping for
  the whole node. `mpls_support_ftn_build` builds one per **bound interface** in both modes and
  rebinds the FEC name to carry that interface, which is the name the forwarding path computes
  for an arriving packet. The specification and acceptance test 45 now say so.
* **Section 8.2's state kinds were inferred, and one was wrong.** The forced/unforced flag is
  written literally in the generated process code; `mpls_discovery_mgr` has no forced state, so
  its UDP session opens at the discovery start time rather than at process creation. Section 26
  item 23 is resolved.
* **Section 4.3 called the configured weights a probability split.** They are a ratio: the model
  renormalises them on every bind, on every release and on every failure or recovery. Acceptance
  test 13 now expects 60000/40000/0 after a failure, not 30000/20000/50000.
* **Section 14.4's size is header-inclusive.** `rsvp_msg_size_get` already counts the eight header
  bytes, so adding them again made every RSVP message 8 bytes too large with a `message_length`
  8 too high. A Path is 112 bytes on the wire.
* **Sections 3.5 and 11.7's sentinels.** `IPC_INTF_TBL_INDEX_NULL0` is -10 and `_LDP_BIND` is -30.
  This module had invented -2 and -3, so the Null0 discard could never fire; both now come from
  the ip module, which is what writes them.
* **Sections 16.2, 21.2, 22.3 and 3.4** each pinned one value the implementation had guessed: the
  conformance predicate takes three masks and no `include_all`; a configured EXP/PHB map answers 0
  for a row it does not hold, and any EXP above 7 is AF11; the PLR's label rewrite is
  unconditional with the null label as its default; and `bottom_label` starts at the null label.
* **Two prose fragments of reference documentation** had survived in section 20's log-message
  table and are reworded; the code never contained any.

## The attribute interface

### The published interface, and what an empty one means

`FsmDef::attributes` is the list a model *declares*: the names, types, defaults, units, doc
strings and symbol maps that `process::Network` seeds onto a module at creation, that
`Network::attr_symbol` resolves display strings through, that the process editor encodes and
that the CLI lists. A model with an empty list cannot be configured from the CLI or the
interface at all.

An empty list is not automatically a gap. A reference `.pr.m` file's string table begins with
the model's *own* attributes and then the inherited module set (`begsim intrpt`, `doc file`,
`nd_module`, ... `super priority`); a model whose table starts straight at `begsim intrpt`
declares nothing of its own, and for that model an empty list here is the parity-correct answer.
Every model of this module was checked that way against the installed reference.

**The override rule.** Each of these modules already had its configuration as a C++ setup
struct, and existing scenarios and tests fill it programmatically. Declaring an attribute must
not break them, so the seam between the two obeys one rule everywhere: *an attribute whose
current value differs from the default its model declared wins over the setup struct; an
attribute that is absent, or still at its declared default, leaves the setup alone.* It is
idempotent, it changes no run that does not set an attribute, and a declared default is always
the value **this port** falls back to -- never the reference's, where the two differ -- so a
user who leaves a setting alone gets the behaviour the module has always had. Where a
reference default differs from the shipped one, the attribute's own doc string says so.

Four of the eight models declare attributes of their own in the reference, and all four now
declare them here: `mpls_mgr` publishes `MPLS Parameters` (spec 18.3) plus the seven simulation
attributes of 18.2, `mpls_config` the five `MPLS_Config` attributes of 18.1 and the name the node
model promotes the trunk table under, `mpls_ldp_mgr` `LDP Parameters` (18.4), and `rsvp` `RSVP
Protocol Parameters` (18.5) together with this port's own `rsvp jitter` and `rsvp sim
efficiency`. `mpls_discovery_mgr`, `mpls_session_mgr`, `mpls_lsp_mgr` and `mpls_ldp_topo` declare
nothing, matching their own model files.

Two details are worth recording. `MPLS Parameters` and `LDP Parameters` each hold a leaf called
`Status`, and `AttrDef` is flat, so those two are declared and read under their dotted paths;
every other leaf of spec 18 is unique across the four models and keeps its own name. And the
three managers of one node hold three separate copies of `MplsSetup`, one under each module's
object id, so each reads the interface off its own module over its own copy -- which is why an
`rsvp` attribute has to be set on the `rsvp` module and an LDP one on the `ldp` module.

## Tests

`netlab_mpls_tests`, 123 cases. The acceptance tests of spec 25 are named after their numbers:

| Tests | File |
|---|---|
| 1, 2, 3, 13, 14, 34, 45, 46 | `test_lib.cpp` |
| 4, 5 | `test_fec.cpp` |
| 6, 7, 8, 9, 10, 11, 12 | `test_forward.cpp` |
| 15, 16, 17, 18, 20, 21 | `test_ldp.cpp` |
| 19, 22, 23, 24, 25 | `test_processes.cpp` |
| 26, 27, 29, 30, 31, 36, 41, 42, 43, 44 | `test_rsvp_proc.cpp` |
| 28 | `test_rsvp_msg.cpp` |
| 32, 33 | `test_protection.cpp` |
| 35, 37 | `test_attributes.cpp` |
| 49 | `test_determinism.cpp` |
| 50 | `test_ldp.cpp` |
| 47, 48 | `../ip/tests/test_mpls_hooks.cpp` |
| — | `test_invoke.cpp` |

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
* **The flow statistics are names, not writers — and this entry understated it until 2026-12-17.**
  Of the sixteen object statistics, the four `LSP.Traffic *` rates, `LSP.Delay (seconds)` and the
  recovery and reroute times are written. `LSP.Utilization` is registered but never sampled,
  because spec 26.14 could not establish its sampling rule. Two corrections, both found by
  `sim/validation/cases/mpls-rsvp-te-signalling.md` section 2 and re-checked here:

  * **`LSP.Setup Time (seconds)` is now written — fixed 2026-12-17.** Until then its registrar,
    `LspStatTable::ensure_setup_time`, was called from `tests/test_attributes.cpp` and **from
    nowhere in `src/`**, so the two write sites in the RSVP and LSP processes both sat behind a
    validity check that could never be true. The RSVP process now registers it where it stamps
    `estab_start_time` — on the node that begins the setup, which is the node that will later time
    it. That placement is the reference's: spec-mpls.md 19.1 records that `[rsvp.c]` is the only
    file that registers this name, so a CR-LDP-only run produces no sample, and the write site in
    the LSP process stays correctly unreachable unless RSVP registered the handle for that LSP on
    that node. Verified by `netlab_mpls_tests`: a three-hop RSVP-TE LSP yields exactly one sample
    at the head end, between 0 and the run length, with the LSP active; the transit hop has no
    registration against the LSP at all. Checked by removing the call again — the test failed at
    the registration.
  * **The seven `Flows.*` names are not registered**, not merely unsampled: no registrar is called
    for any of them anywhere in `src/` (`grep -rn 'Flows\.' src/` is empty). This one is a feature,
    not a missing call, and the earlier entry understated it by pairing it with the setup-time fix.
    Spec-mpls.md 19.1 records what the reference does: the flow statistics are **per flow**, held in
    two per-NHLFE string hash tables (`nhlfe_in_flows_hash_table_ptr`,
    `nhlfe_out_flows_hash_table_ptr`, 20 buckets / 100 items each) keyed by the flow name and
    annotated with `op_stat_annotate`. There is no flow table in this module, so there is nothing to
    key the seven handles by; registering them as module statistics would be the wrong shape and
    would produce seven empty series that read as implemented. The work is the per-NHLFE flow table
    and its naming, after which three of the seven still have no sampling rule (`Flows.Flow
    Utilization` and `Flows.Throughput (bits/sec)` fall under spec item 26.14, as does
    `LSP.Utilization`). Not fixed, and the names remain constants in `include/netlab/mpls/stats.hpp`
    with nothing behind them.

  `RSVP.Resv Conf Messages Received (packets/sec)` is the same shape of defect with a smaller
  consequence: registered, and no writer anywhere.
* **Acceptance tests 38 to 40 need a reference capture.** They compare aggregates against a
  captured `opnet.ref`, and the validate module has none yet.
* **A reservation state knows whether it owns its label.** `ResvState::owns_label` is true only
  on a transit LSR, which allocated the label out of its own space; a head end's state carries the
  label its downstream hop allocated and the egress's carries the null label. The release path
  checks it, so tearing one LSP down on a node that is a head end for it and a transit LSR for
  another cannot free the other LSP's incoming label.
* **Only RSVP-TE sessions are handled.** A Path whose session carries no LSP identifier — a plain
  RSVP reservation — is counted (`Rsvp::non_te_sessions_ignored()`) and dropped at the entry
  point, because the application interface of spec 13.4 that would create one is not modelled and
  every state here is keyed by the session and its LSP name. The two Resv *refresh* sends of spec
  15.7 part C exist only for such sessions and are not implemented either. When the application
  interface arrives, both come with it, together with a state table keyed on the session alone.
* **A merge node's expected label is configuration.** Because the shared path list is read-only
  during a run, a label a transit node allocates while signalling goes into that node's own
  runtime record, so the point of local repair sees only the label the scenario configured for the
  merge node (spec 22.3). That is the same limit as the item above it — no record-route object is
  signalled — but it is worth naming separately: a bypass over a *dynamically* signalled hop will
  push the null label until `rsvp_handle_local_protection_request` and the record-route object
  exist, and the label the merge node expects then travels in the signalling message.
* **IP must compute the FEC name with the arrival interface.** The FTN is keyed by a name whose
  seventh field is the interface the packet arrived on (spec 5.1, 5.3). Nothing in the ip module
  fills `mpls_fec_name` yet; when it does, it has to use the arrival interface or no FTN entry
  will match.
* **The configuration log of `mpls_ldp_mgr`'s one-shot fast-reroute warning is still a stack-local
  log.** Every other writer owns its log handle (so the configured message limit is reached), but
  that one message is written at most once per run from an init path, so it was left alone.
* **Label withdrawal, loop detection and the Address messages are absent by design**, as spec 23
  items 12, 13 and 21 record: the reference model does not implement them either, and the
  consequence — the model's LDP converges faster than real LDP — is reproduced rather than fixed.

### `state_vars` describes our own state (2026-12-17)

This module's `FsmDef::state_vars` (and `temp_vars`) list the members its own classes declare, in
our names and our C++ types — not the reference's state-variable block, which is C in the
reference's header types and identifiers. `sim/CONTRACT.md`'s clean-room rule enumerates what may
be taken from the installation and a declaration is not on that list. The convention is in
`sim/docs/model-authoring.md`; the change and what it was measured against are in
`sim/docs/validation.md` section 28.
