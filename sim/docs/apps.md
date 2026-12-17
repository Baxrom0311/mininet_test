# `apps` — application layer and traffic generators

> **Known disagreements with the reference live in [`reference-findings.md`](reference-findings.md).**
> That register is the list this document defers to: an entry there is open until a pull request
> closes it, and a machine-checked test keeps the declared count honest. Anything this document
> says that the register contradicts, the register wins.

Library `netlab_apps`, namespace `netlab::apps`. Everything here is a **process model on
`netlab::process`** (FSM table + bound executives + the `op_*` KP layer), as an OPNET model is;
nothing talks to the kernel directly. The behaviour specification is
[`spec-udp-apps.md`](spec-udp-apps.md); section 21 of that file lists the corrections this module
made to it and the mechanisms where our kernel forced a different implementation with the same
observable behaviour.

## Process models

| Model | Role |
|---|---|
| `application_config` | parses `Application Definitions`, `Voice Encoder Schemes`, `Voice Conversation Environments`, `MOS Advantage Factors` |
| `profile_config` | parses `Profile Configuration` |
| `task_config` | parses `Task Specification` (custom application tasks and phases) |
| `tpal_v3` | the Transport Protocol Adaptation Layer: service registry, sessions, ports, the ten session statistics, pluggable transports (`ddp` built in) |
| `gna_clsvr_mgr` | root process of the `application` module: client manager **and** generic server |
| `gna_profile_mgr` | one per running profile instance |
| `gna_ftp_mgr` / `gna_ftp_cli` | FTP session scheduling / one session per file |
| `gna_email_mgr` / `gna_email_cli` | email send and receive groups |
| `gna_print_mgr` / `gna_print_cli` | print jobs |
| `gna_database_mgr` | one long session, entry/query transactions |
| `gna_rlogin_mgr` | one long session, echoed commands |
| `gna_http_mgr` / `gna_http_cli` | the HTTP page model and one transport connection |
| `gna_voice_calling_mgr` / `gna_voice_called_mgr` | voice with the talk-spurt/silence source and the E-model MOS |
| `gna_video_calling_mgr` / `gna_video_called_mgr` | video conferencing with SETUP/CONNECT signalling |
| `gna_custom_app_mgr` / `gna_task_mgr` / `gna_phase_cli` | the custom application (tasks → phases → requests/responses) |
| `simple_source` / `bursty_source` | the `traf_gen` traffic generators |

`register_models(net, env)` registers all of them plus the `gna`, `gna_sup_phase_packet`,
`gna_http_sess_info`, `tpal_req`, `tpal_ind`, `tpal_serv_reg` and `tpal_ddp_cmd` formats. One
`AppsEnv` is shared by every model of a network (the simulation-wide registries of the real model's
`oms_data_def` package); there is no global state.

### The three TPAL ICIs this module shares with `udp` (fixed 2026-12-17)

`tpal_req`, `tpal_ind` and `tpal_serv_reg` are declared by this module and by `udp`. A format is
found by name, so the module that registers second loses every write to an attribute the registered
definition does not have, and `set_*` returns an error its call site discards. The two declarations
disagreed until 2026-12-17, and this module's was the divergent one:

- **`tpal_req`** was thirteen attributes. `tpal/tpal_req.ic.m` declares fourteen; the missing one
  was `RSVP Parameters`, thirteenth in the file. `udp` also appends one attribute of its own,
  `Want Indication`, which is attested nowhere in the installation — the reference passes the same
  thing as a C argument of its open_process function. That absence changed a decision rather than
  losing a value: `udp/src/api.cpp` writes 0 for an application that asked not to be told when its
  session opens, and `udp/src/tpal_intf_udp.cpp` reads the attribute with a default of 1, so the
  refused write turned the "no" into a "yes". See `sim/docs/udp.md` for the measurement.
- **`tpal_ind`** had the right eight names in the right order and differed only in widths.
- **`tpal_serv_reg`** put `Protocol` last. `tpal/tpal_serv_reg.ic.m` puts it **first**.

All three are now declared here exactly as `udp` declares them, with width-free integer attributes —
an ICI of the reference declares no width, and a width there only adds a range check that can refuse
a legitimate value (`sim/docs/validation.md` section 24). `netlab_format_agreement_tests` holds the
two declarations in step, in both registration orders.

## Building a scenario

```cpp
auto env = std::make_shared<apps::AppsEnv>();
process::Network net({.seed = 1, .partitions = 2, .threads = 4});
apps::register_models(net, env);

const ObjId appcfg = apps::add_application_config(net);      // "Application Config" node
apps::write_application_definitions(net, appcfg, apps::default_application_definitions());
apps::write_voice_tables(net, appcfg, apps::all_encoder_schemes(),
                         apps::all_conversation_environments(), apps::default_advantage_factors());
const ObjId profcfg = apps::add_profile_config(net);          // "Profile Config" node
apps::write_profiles(net, profcfg, apps::sample_profiles());

// a workstation: modules `application` (gna_clsvr_mgr) and `tpal` (tpal_v3), streams both ways
// ... plus, per server, apps::write_supported_services(net, server_app, {{"All Services"}});
//     per client, apps::write_supported_profiles(net, client_app, {"Engineer"});
//     and apps::write_destination_preference(...) to map a symbolic server to a node name.

apps::load_configuration(net, *env);   // MUST run before the simulation (see below)
(void)net.run_until(SimTime::from_seconds(1000));
```

`tests/appnet.hpp` builds exactly this (plus Direct Delivery links between the `tpal` modules) and
is the shortest reference.

## Determinism

Same seed ⇒ bit-identical statistics for any partition count and any thread count, checked by
`test_determinism.cpp` with all nine applications running together over 1/2/4 partitions and
1/2/4/8 threads, in both placements (client in partition 0 and in partition 1) and with a profile
that starts at t = 0, i.e. inside the first parallel window. Two rules make that work and both are load-bearing:

- **`load_configuration` before the run.** Two partitions may process their t = 0 events in either
  order, so a registry that one node writes during the run and another node reads is not
  reproducible. **Every** registry is filled up front - the application/profile/task definitions and
  the voice tables from the configuration objects, the TPAL address map from the `tpal_v3` modules
  and the TPAL service list from the servers' `Application: Supported Services` rows - and the
  process models that would otherwise write them skip that step. The address map and the service
  list used to be written during the run (`tpal_v3`'s begsim interrupt, `gna_clsvr_mgr`'s t = 0
  SERV_REG) and read during the run, so a profile that started inside the first parallel window
  could give two different results for the same seed; `test_determinism.cpp` now has a case whose
  profile starts at t = 0.
- **Ordered registries.** The TPAL service list has a deterministic total order (service, protocol,
  port, host, node) instead of registration order; no `unordered_*` container is iterated anywhere.
- **A failed lookup is an error, not a log line.** `op_sim_error(Warning, ...)` goes to
  `Network::logs()`, so a run in which every application session failed to open used to look clean
  to `errors().empty()`. A missing service or host is now a recoverable error, and the determinism
  digest contains the message log as well.

Per-process RNG streams do the rest: every distribution outcome is drawn through
`op_dist_outcome`, i.e. from the drawing process's own substream, so the interleaving of processes
cannot change any sequence.

## Transport

Applications only ever talk to TPAL (`tpal::session_open` / `session_send` / `session_close` and
the `tpal_req` / `tpal_ind` ICIs). The transport below it is a `tpal::TpalTransport`:

- `ddp` — Direct Delivery, built in: the wrapper packet goes to the destination node's `tpal`
  module over a stream, so it bypasses every protocol layer. The stream delay is the modelled
  network latency and, across partitions, the kernel lookahead.
- `udp`, `tcp` — to be contributed by the `udp` and `tcp` modules as transport interface children
  (`tpal_intf_udp_v3`, `tpal_intf_tcp_v3`) through the same interface, or by moving `tpal_v3` into
  one of those modules. See item 12 of spec section 21: **this is the one interface that must be
  reconciled** with the parallel wave-3 work. Until then, a node's
  `Application: Transport Protocol Specification` is set to `ddp` in every test of this module.

`TpalTransport` grew two virtuals for that interface, and they are what makes a transport whose
peer module sits in the **same node** possible at all:

- `owns_input(src_module)` — TPAL's own classification of a stream interrupt is "from another
  `tpal` module ⇒ transport data, anything else ⇒ an application request", which is right for
  Direct Delivery and wrong for UDP and TCP: their datagram comes back up from a module of this
  node, so without the claim it would be taken for an application's send. Default false, so `ddp`
  keeps the old rule exactly.
- `read_arrival(ici)` — the sender's identity, as the ICI installed with an arriving packet says
  it. The default is the `tpal_ddp_cmd` layout, where `src_addr` already holds the peer's TPAL
  address; a transport that names the peer by a *network* address translates here, so that TPAL
  keeps matching sessions on TPAL addresses only.

`TpalRoot::attach_transport` adds one before the run, the way a node model adds a
`tpal_intf_<protocol>_v3` module. The first user is
`sim/modules/validate/src/udp_app_bridge.{hpp,cpp}`, the `udp` transport the validation case
`udp-app-throughput` needs; that file states what it is, what it is not, and that it disappears
when the two modules' TPALs reconcile.

## Memory and the hot path

Nothing in the module grows with the simulated time:

- TPAL erases a session record when the session closes and keeps the live sessions in a
  `std::map` keyed by session id (ascending id = creation order, so the "first passive session on
  this port" rule stays deterministic) plus a map of the local ports in use. The per-packet lookup is
  therefore O(log *open sessions*) instead of a linear scan over every session the run ever opened.
- A session resolves the output stream towards its peer's `tpal` module **once**, when it learns its
  remote address. Resolving it per packet meant one lookup in the process-wide `AppsEnv` address map,
  behind its single mutex, for every application packet in the simulation.
- The instance blocks (`NamAppl`, `ClientMem`, `HttpConnMem`, `TaskMem`, `PhaseMem`, `ProfileMem`)
  live in `InstanceStore`s and are freed when their last holder releases them. `NamAppl` is reference
  counted - the application manager holds one reference and every child block it hands the pointer to
  holds one more. `release()` really frees the block instead of recycling it, so a missed release or
  retain is a use-after-free under ASan rather than two owners of the same block.
- The FTP/Email/Print managers and the HTTP manager destroy their process in their end state once
  their client processes are gone, as the real models' `end` states do.

## Statistics

The names are the model's (spec section 16): `Client Ftp.*`, `Client Email.*`, `Client Print.*`,
`Client DB [Entry|Query].*`, `Client Remote Login.*`, `Client Http.*`,
`Voice [Calling|Called] Party.*`, `Voice Application.*`, `Video [Calling|Called] Party.*`,
`Video Conferencing.*`, the phase statistics grouped by phase name, `Custom Application.*`,
`Server <T>.*` and `Server Performance.*` on the server, `<G>.*` globally, `DDP.Session *` on the
`tpal` module and `Generator.*` / `Traffic Source.*` for the generators. Client statistics are
dimensioned by the (profile, application) pair and annotated `"profile / application"`; rate
statistics are written as the value followed by an extra `0.0` sample, as the real models do, and
they count the **complete** application packet: a client writes one sample before segmenting and
one for each reassembled packet it receives, the server does the same on arrival, and only the
server's response path counts packets per segment. The segments themselves are visible one layer
down, in the TPAL session send and receive rates.

## The attribute interface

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

Seven of the module's 25 models declare an attribute of their own in the reference, and all
seven declare one here: `application_config` (`Application Definitions`), `profile_config`
(`Profile Specification`), `task_config` (`Task Specification`), `gna_clsvr_mgr`,
`simple_source`, `bursty_source` and `tpal_v3`. A test walks the whole registry and requires
that set exactly, so a model that grows or loses an interface cannot do it silently. The other
18 declare nothing, and neither do their own model files.

One deviation, now recorded rather than silent. The reference names the profile table `Profile
Specification` on the `profile_config` **module** and promotes it into the node model as `Profile
Configuration`; this port has always written and read the promoted name on the module. The
declared interface uses the reference's own module name, because the validation harness compares
by name, and the reader accepts both: `Profile Specification` first, `Profile Configuration` as
the fallback. `task_config` needs no such treatment -- `Task Specification` is the name on both
sides. `Application Definitions` was already declared but with an integer default and no doc
string; its default is now the string `None`, as in the reference.

## Tests

`ctest -R netlab_apps_tests` (77 test cases, 1586 assertions), including
`tests/test_regressions.cpp`, one case per defect the wave-3 adversarial review found (section 22 of
the spec). Acceptance tests 7, 8 and 10 to 31 of spec section
19 are covered (items 1-6 and 9 belong to the `udp` module), plus the shipped configuration tables,
the attribute round trip through the three configuration objects, distribution checks with fixed
seeds against closed forms (exponential interarrivals and sizes, the duty cycle of a
silence-suppressed call, the server service time, the segment counts, the E-model MOS value, the
0.75/0.25 popularity split), and the determinism sweep.

Green under GCC 15 + ASan/UBSan, Clang 21 + ASan/UBSan and GCC + TSAN
(`-DNETLAB_SANITIZE=OFF -DNETLAB_TSAN=ON`).

## Open items measured against the reference simulator

### Issue A-V1 (open, OURS): a zero frame size does not make a video application undefined

MEASURED 2026-12-10 while making the `udp-app-throughput` scenarios correspond
(`sim/validation/cases/udp-app-throughput.md`). The reference's video configuration parser decides
whether the application is defined **at all** by testing *both* frame-size strings of a Video
Conferencing row against the exact text of a zero constant, and treats the whole application as
undefined if **either** of them matches - no error, no log entry, and the scenario then runs with
no traffic. Our parser (`sim/modules/apps/src/config.cpp`, the `AppKind::Video` branch of the
application-definition reader) reads both frame sizes and applies no such rule, so the application
is defined and its stream sends zero-byte frames instead.

Quantified: with `Incoming Stream Frame Size` = `constant (0)` and everything else as the
validation case configures it, our scenario runs its full 10028 events (seed 17001) and writes all
nine of the case's statistics - the zero changes nothing in that run but the size of one warm-up
frame, measured: `run-stats --seed 17001` is byte-identical with it and without it. The reference,
given the same value, defines no application, registers every statistic, writes none of them and
completes a 15 s run in 246 events. Nothing in between: it is a cliff, not a difference in a
number, which is why it cannot show up as a failing statistic anywhere.

Not fixed here: the fix is a change to this module's own definition reader (a video row whose
incoming **or** outgoing frame size is the zero constant defines no application), not to a
validation case, and it moves no number in any case we run. When it lands,
`sim/modules/validate/src/case_udp_app_throughput.cpp` must keep the non-zero reverse frame size it
now has - with the rule implemented, a zero there would make that case run empty on our side too,
which is exactly what the test in `sim/modules/validate/tests/test_udp_app_case.cpp` pins.
