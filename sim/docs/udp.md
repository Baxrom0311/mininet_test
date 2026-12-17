# udp module (netlab::udp) — what is implemented and where

Library `netlab_udp`. Depends on `core`, `kernel`, `packet`, `netaddr`, `process`.
The behaviour this module reproduces is specified in `spec-udp-apps.md` sections 4, 5 and 5.8;
that file is the contract, this one is the map from it to the code.

## Layout

| File | Contents |
|---|---|
| `include/netlab/udp/constants.hpp` | `UDPC_*`, `TPALC_*`, the special ports, the process-model and `protocol` names |
| `include/netlab/udp/inet_address.hpp` | `InetAddress`: an IPv4 or IPv6 address or "invalid", as a value |
| `include/netlab/udp/formats.hpp` | `udp_dgram_v2`, the TPAL wrapper, and the ten ICI formats |
| `include/netlab/udp/udp.hpp` | `UdpProcess` — the FSM `rip_udp_v3` and its port table |
| `include/netlab/udp/tpal.hpp` | `TpalRoot` (`tpal_v3`), `TpalIntfUdp` (`tpal_intf_udp_v3`), `TpalGlobals`, `register_udp`, and the application-facing calls of section 5.8 |
| `include/netlab/udp/log_limit.hpp` | `LogLimiter`: the per-message cap on the simulation-log entries a packet path may write |

Tests mirror the spec's acceptance tests: `test_udp_bind` (1), `test_udp_send` (2, 3, 5),
`test_udp_arrive` (4), `test_tpal` and `test_tpal_mcast` (7, 8), `test_e2e` (8, 9),
`test_determinism` (6), `test_formats` (sizes and the address type). `test_tpal_fidelity` holds the
regressions of the three reviews: the reserved host names, the service-port rule, the per-session
indication ICI, the duplicate-registration test, the subnet and IP-mode rules of the random-server
choice, the session gauge after a failed open and the paths that must not strand a packet.

## Deliberate deviations, and why

Each one is argued in the spec at the place it applies; collected here so a reviewer can find
them quickly.

1. **Session handles are integers, not pointers.** The reference puts a C session pointer in the
   ICI's `Session ID`. We put `(transport module objid << 32) | counter`. The determinism rule
   forbids pointer-derived ids in anything that affects results, and the handle doubles as the
   routing key for a later send or close.
2. **Addresses are values and ICI address fields are text.** The reference passes
   `InetT_Address*` and frees it on the receiving side. `InetAddress` is a value type; an "inet"
   ICI field holds the canonical text form (`""` = invalid), a v4 ICI field the IPv4 integer with
   -16843010 for invalid. No ownership rules leak into the interface, and the ip module can read
   the fields without sharing our types.
3. **The service registry and address map are ordered, not chronological.** The reference walks a
   list in registration order. Ours is keyed by (owning tpal module objid, per-module counter), so
   the order cannot depend on which partition initialised first. For a model where each node
   registers once at init the two orders agree.
4. **Event classification by (interrupt type, source).** The reference's UDP interface splits on
   the invocation mode and relies on `op_intrpt_port_register` taking over the transport's stream;
   that KP is not implemented in `netlab::process`, and the mode split does not survive reading
   (spec 5.2). The TPAL root forwards a stream interrupt from a transport module to that
   transport's interface child instead (state `xport`).
5. **One ICI object per long-lived role, as in the reference.** `UdpProcess` keeps its
   `inet_encap_req` and the two application ICIs and rewrites them per datagram, because the stale
   fields that leaves behind are observable (spec 4.4 step 5 and acceptance test 5). TPAL keeps one
   `tpal_ind` ICI **inside each session record** for the same reason: the reference writes only
   four fields of it at open time, `Remote Address` / `Remote Port` when a passive session adopts
   its peer and `interface received` on each delivery, so what an indication carries depends on
   what has happened to that session so far. (An earlier version of this module rebuilt the ICI
   from the session record on every use and claimed that could not differ. It could: an open
   confirmation carried a remote address the reference does not put there, and the interface
   address was process-wide, so an indication for one session could report the interface of a
   datagram another session had received.)
6. **Every ICI of these formats is created through `formats::create_ici`.** `packet::FieldDef` has
   no default-value support and a fresh record zero-initialises every field, so the declared
   defaults of spec 4.7 only reach a reader if the creator applies them. The factory holds one
   table of (field, default) pairs per format; spec 5.8.5 requires the ip and apps modules to use
   it as well.
7. **The simulation-wide tables answer by simulation time, not by wall clock.** See below.
8. **Log entries on a packet path are capped per message.** `op_prg_log_entry_write` appends to one
   unbounded network-wide vector under a global mutex; "no application bound to this port" or "no
   session for this datagram" is normal traffic, not an error, and one entry per packet would grow
   memory with the traffic and serialise it. The first ten occurrences of each message are written
   (the tenth says the rest are suppressed) and the counters stay readable
   (`UdpProcess::dropped_unknown_port`, `TpalIntfUdp::no_session_datagrams`,
   `unregistered_source_datagrams`).

## The two simulation-wide tables, and why they answer by simulation time

`TpalGlobals` holds the TPAL address map and the service registry of the whole simulation: state
every node writes at init and reads whenever an application opens a session. The kernel runs
partitions concurrently *within one simulation time* (`sim/docs/kernel.md`: with a run-ahead cap of
0 - the process module's default - only simultaneous events of different partitions overlap), so a
mutex makes such a table race-free but not reproducible: whether a lookup at time T sees a
registration written at T depends on which thread got there first, and the outcome then depends on
the partition count. (Measured by one of the reviews: the module's own determinism scenario with
the registrations moved onto the clients' open time produced five different result digests over a
1/2/4-partition x 1/2/4/8-thread matrix.)

Every entry therefore carries the `SimTime` of its write, and the lookups model code uses
(`services(at)`, `address_by_name(name, at)`, `address_by_ip(ip, at)`) answer only with entries
written **strictly before** `at`. Visibility is then a function of simulation time alone: identical
for every partition and thread count, and identical between runs. Entries published before the run
(the unspecified host) carry `kTpalStaticEntry` and are always visible. `all_services()`,
`any_address_by_name()` and `any_address_by_ip()` ignore the stamps and exist for tests and tools
outside a run.

What it costs: a registration made at time T is invisible at T, so a server cannot register a
service and have a client of another node open it in the same instant (one picosecond later works).
A sequential simulator would order those two events by their event keys and could show the entry;
we trade that for a result that does not depend on the partitioning. The guarantee needs the
run-ahead cap to be 0 (the default): with a positive cap a partition may execute an event at T
while another partition has not yet written an entry stamped before T.

The address map also carries an index by address text, so the receive path's "which host is this
datagram from" is an O(log N) lookup and not a scan of every node in the simulation - and the
lookup only happens when a session cannot be matched by the IP address it is already talking to.

## Reproduced reference defects

Pinned by tests, because a 1:1 rebuild has to show the same numbers:

- an OPEN whose local port is already bound increments `UDP.Number of Sessions over UDP` before it
  asks UDP to bind and never gives it back, so the gauge stays one too high for the rest of the run
  (spec 5.3 step 5);
- `src_minor_port` of a datagram holds its format default (0) until the SEND state writes it, which
  it does on every datagram; nothing is ever read out of a pooled packet body (an earlier note in
  this file said the field is "left as the pooled allocation found it", which would have been a
  determinism defect by itself - packet bodies come from a per-partition pool);
- the UDP checksum is never computed and never verified, and the length field is never read on
  receive;
- a second CREATE_PORT for a bound port answers `UDPC_IND_EADDRINUSE` and leaves the first TCB in
  place, including the duplicate-TCB and port-sequence quirks pinned in `test_udp_bind`.

## What this module needs from `ip`

Spec section 5.8.5. In short: the `ip_encap` process registers `protocol = "ip_encap"`,
`node objid`, `module objid` and `primary address` in the process registry, takes a
`udp_dgram_v2` with an `inet_encap_req` ICI downwards and hands datagrams up with an
`inet_encap_ind` ICI. Until it exists, a node may state its address as the node attribute
`Primary IP Address`, and the tests drive UDP through a stand-in in `tests/harness.*` that only
carries datagrams between two nodes with a propagation and a transmission delay.

## Driven end to end by a validation case (2026-12-10)

`sim/validation/cases/udp-app-throughput.md` is the first scenario in which this module carries a
real application's traffic over real IP: `gna_clsvr_mgr`/`gna_video_calling_mgr` (the `apps`
module) → `tpal_v3` (the `apps` module's) → **`rip_udp_v3` (this module)** → `ip_encap_v4` →
`ip_dispatch` → a router → back up the same five layers. Every number it compares is exact and
all nine match the closed form; `UDP.Traffic Sent (Bytes/Sec)` and
`UDP.Traffic Received (Bytes/Sec)` are two of them, and they are what pins this module's 8-byte
header: the application layer's own rate statistic and UDP's differ by exactly 8 bytes per frame.

Three things that scenario established about *using* this module, recorded here because each cost
a debugging round and none of them is in the spec:

1. **`udp` must be created before the application module.** A module's events at one simulation
   instant are ordered by its objid, and the application manager's t = 0 self interrupt forces a
   CREATE_PORT at UDP. With the application module created first, UDP was still parked in `init`,
   reported "no transition for this interrupt", bound no port, and the whole scenario ran 41
   events with every layer reporting success.
2. **`op_ici_install` takes a copy**, so the `status` UDP writes back has to be read out of the
   *installed* ICI (`op_kp_module()->installed_ici()`), not out of the local object the caller
   filled in. `TpalIntfUdp` already does it that way; a second caller that did not made every
   open fail silently.
3. **`register_udp` registers this module's own `tpal_v3`.** A scenario that uses the `apps`
   module's TPAL must register only `UdpProcess` and `formats::register_all`, or the two
   process-model names clash and a foreign model runs on every node.

### Measured against the reference simulator (2026-12-10)

That case is now compared against the reference simulator over ten seeds, and **both of this
module's statistics agree exactly**: `UDP.Traffic Sent (Bytes/Sec)` and
`UDP.Traffic Received (Bytes/Sec)` are 10080 on both sides and on all ten seeds, against an
application rate of 10000 bytes/s, which pins the 8-byte header per datagram to the byte. No
disagreement about this module was found.

One behaviour of ours was confirmed rather than assumed, and it is confirmed by an *accident* of
the reference scenario rather than by anything we asked it: with the reference router's default
routing protocol left on, its updates arrive at a host on a port nothing is bound to, and the
reference's UDP **counts the datagram and then discards it** - the measured
`UDP.Traffic Received (Bytes/Sec)` carries one 52-byte sample (a 44-byte update plus this header)
at the instant of the update, followed by the log entry that says it was dropped for having no
listener. `UdpProcess::arrive_enter` writes both receive statistics at the top of the ARRIVE path
and only then looks the port up, which is the same order. (The compared capture switches that
routing protocol off, because our scenario has none; see
`sim/validation/cases/udp-app-throughput.md`.)

## Known gaps

- No TCP interface child (`tpal_intf_tcp_v3`): `TpalRoot` knows the protocol name and will create
  the child once the tcp module provides the model, and the service registry already accepts `tcp`
  registrations (they are dropped with a log entry while no tcp module is attached).
- TPAL's broadcast send puts one copy on the limited broadcast address rather than one per
  interface subnet broadcast, and "is this node multicast enabled" is the node toggle
  `Multicast Mode` (default on) rather than a walk over IP's interface table. Both wait on `ip`.
- `tpal_intf_rsvp`, the DDP transport and the LAN (`llm`) bookkeeping of CREATE_PORT are out of
  scope for this wave; the places they hook into are marked in the code.
- **The "connected node" rule is not implemented.** The reference calls a node connected if it has a
  radio or bus transmitter, or a point-to-point transmitter with a link, and resolves a random-host
  open on an *unconnected* node to the node itself. There is no transmitter inventory to walk until
  the ethernet and ip modules land, so the field and its branch are left out of the code entirely
  rather than hard-coded to "connected"; a link-less node simply finds no server. The code has to
  grow a real test of the topology, not a constant, when the inventory exists.
- **A node's IP mode comes from its one primary address** (v4-only or v6-only), so the IP-mode
  compatibility filter of `serv_select` (spec 5.1) never sees a dual-stack node. The reference reads
  the node's whole interface table.
- **`TpalRoot` has seven states, not the reference's eleven**: the five `pre_init*` stages only
  decide *when* the process registry entry appears, and we publish it in the `begsim` executive, one
  round earlier, like every other model of this project (spec 5.1 argues why).
- **No session can be opened at simulation time 0**, and none at the exact instant a service is
  registered: the tables answer by simulation time (see above).

## ICI formats this module declares that another module declares differently

Found on 2026-12-17 by `netlab_format_agreement_tests`, which registers every module's formats
into its own registry and compares every name that more than one module declares. Each of these is
a defect: a format is found by name, so where two declarations disagree, the module that registers
second writes fields the registered format does not have, `set_*` returns an error the call site
discards, and the reader reads a field that was never set. Nothing distinguishes a value lost that
way from one never written. The test pins the list by name so that it can only shrink.

This module's declarations of all four encapsulation ICIs are the reference's in names, kinds and
field order, and so are the three TPAL ICIs. **Nothing is left on this list.** The TPAL trio was the
last of it; what follows is what it was and how it was settled.

### The three TPAL ICIs, fixed 2026-12-17

Read off `tpal/tpal_req.ic.m` (fourteen attributes), `tpal/tpal_ind.ic.m` (eight) and
`tpal/tpal_serv_reg.ic.m` (five). What `apps` declared, and why each mattered:

| format | what `apps` declared | what the files say |
|---|---|---|
| `tpal_req` | thirteen attributes: no `RSVP Parameters`, no `Want Indication`, 32/64-bit widths | fourteen attributes, `RSVP Parameters` thirteenth; `Want Indication` is not one of them |
| `tpal_ind` | the right eight names in the right order, 32/64-bit widths | eight attributes, no declared widths |
| `tpal_serv_reg` | `Protocol` **last** | `Protocol` **first** |

**A correction to this document's own record.** The table above used to say that this module
declares "the reference's list, `RSVP Parameters` and `Want Indication` included". `Want Indication`
is **not** the reference's: `grep -ril 'want.indication'` over the whole installation finds nothing,
and the only "want" under `tpal/` is an English word in a comment of `tpal_api.ex.c`. It is this
module's own attribute, which `src/formats.cpp` has always said in a comment — the summary row
conflated the two. The reference passes the same thing as a C argument of its open_process function
instead.

**It was not a lost field but a changed decision.** `src/api.cpp` writes `Want Indication` as 0 for
an application that asked *not* to be told when its session opens, and `src/tpal_intf_udp.cpp` reads
the attribute with a default of **1**. With `apps` registered first the attribute did not exist, so
the write was refused, the read fell back to the default, and the application's "no" became a "yes".
Measured on the development build (`bmerged`, Debug, ASan/UBSan):

```
before, apps first: fields=13  RSVP Parameters=NO   Want Indication=NO   set_int(0) -> REFUSED  transport sees want_indication=1
before, udp  first: fields=15  RSVP Parameters=yes  Want Indication=yes  set_int(0) -> ok       transport sees want_indication=0
after,  either:     fields=15  RSVP Parameters=yes  Want Indication=yes  set_int(0) -> ok       transport sees want_indication=0
```

`RSVP Parameters` is written only as nil, by this module alone, so losing it cost nothing at run
time — but it is the reference's attribute and `apps` lacking it was still a gap. `apps` now declares
all three exactly as this file does, with width-free integer attributes for the reason section 24 of
`sim/docs/validation.md` measured, and `Protocol` first in `tpal_serv_reg`.

`inet_encap_req` and `inet_encap_ind` were in this list until 2026-12-17, when `tcp` adopted this
module's (the reference's) declaration of them; see sim/docs/tcp.md. `ip_encap_req_v4` and
`ip_encap_ind_v4` left it the same day, when `ip` adopted the reference's order and this module
dropped the bit widths it had put on their address attributes — a signed 32-bit attribute cannot
hold an IPv4 address written as a positive `uint32`, so with this module registered first the `ip`
module's indications lost both addresses for anything from 128.0.0.0 up (sim/docs/ip.md and
sim/docs/validation.md section 24). This module also declares the request's `DF` attribute, which
is `ip`'s addition rather than the reference's, so that the two declarations agree.

Every format this module declares now goes through `FormatRegistry::add_shared`, which refuses a
disagreeing declaration outright. `known_to_disagree` is gone from `src/formats.cpp`: there is no
exception left to list.

`register_all` returns a status, and a failure means two modules of one node declare an ICI name
differently. Three callers outside the tests take it: `udp/src/tpal_globals.cpp` propagates it,
and `rip/src/models.cpp` and `validate/src/case_udp_app_throughput.cpp` — which discarded it until
2026-12-17 — now abort the run through `op_sim_error`.

### `state_vars` describes our own state (2026-12-17)

This module's `FsmDef::state_vars` (and `temp_vars`) list the members its own classes declare, in
our names and our C++ types — not the reference's state-variable block, which is C in the
reference's header types and identifiers. `sim/CONTRACT.md`'s clean-room rule enumerates what may
be taken from the installation and a declaration is not on that list. The convention is in
`sim/docs/model-authoring.md`; the change and what it was measured against are in
`sim/docs/validation.md` section 28.
