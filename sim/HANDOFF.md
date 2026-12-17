# NetLab sim — session handoff (2026-12-10)

Read this first when continuing the project in a new Claude Code session (the work moved
from the owner's Mac to the server `user@100.73.187.66`, repo clone `~/netlab`).

## Goal (owner's words, Uzbek speaker)
Build **OPNET Modeler 14.5 1:1** as our own product: a from-scratch C++23 discrete-event
network simulator with OPNET-class functionality, studied against a real OPNET install but
never copied ("to'g'ridan to'g'ri ko'chirib olmaysan, ko'rib chiqib o'zimizga o'tkazamiz").
Everything is decided; do not re-open design questions. Decisions (all confirmed by owner):

- C++23 everywhere (kernel, models, CLI, UI). No Python in the new product. Old Python NetLab
  (`lab/`) stays as a separate "real mode" (Mininet/FRR) service and is not touched.
- Partitioned conservative parallel DES from the start; same seed ⇒ bit-identical results for
  any thread count. Time = int64 picoseconds. Event order (time, priority, source, seq).
- Model format: FlatBuffers binary `.nlm` (JSON only for `nlmdump`). Results: binary
  `scalars.bin` + columnar `vectors/*.bin`, mmap readers. No OPNET `.ov/.os`.
- Process models: C++ class + FSM data table, JSON export for diagrams. `op_*` KP layer with
  OPNET names/semantics implemented from scratch.
- Validation: analytic theory, determinism (1/2/4/8 threads), then 4–5 small scenarios vs real
  OPNET with 20–30 seeds, aggregate statistics only (single-run comparison is meaningless).
- Protocol order: Ethernet/IP/UDP/TCP → OSPF/RIP/BGP → IS-IS/EIGRP/MPLS/multicast → ATM/FR/
  wireless. Each gated by tests. Then SDN: S1 OpenFlow switch model + own controllers,
  S2 real Ryu/os_ken bridge (real-time pacing), S3 ONOS, S4 virtual-time lockstep.
- UI: Qt 6 desktop (owner chose it; web only if ever needed). Later waves.
- Repo is PRIVATE now. GitHub Actions removed; one workflow at the very end.
- Use the strongest models for all agents (owner: "hamma modellarni yaxshilaridan foydalan").
- Never push/merge/PR without the owner's explicit ok. Never install AI models on the server.

## Where things are
- Branch `sim/foundation` = current integration branch (base `main` 6108372). `sim/` holds
  CMake project; modules core, kernel, rng, results, model, packet (wave 1, merged, reviewed).
- `sim/CONTRACT.md` = rules for every agent (clean-room, determinism, layout, how to study
  the real OPNET). Give it to every agent.
- Real OPNET: Windows 7 VM in docker `opnet_win` on the server. Standard models extracted
  read-only at `~/opnet_std/std/`. `~/bin/winrun '<cmd>' [timeout]` runs cmd.exe commands in
  the VM via the share `~/windows_share` (agent/in,out,done). Study notes (untracked, Mac only
  so far): `docs/opnet-study/01..05*.md`, copied to server `~/netlab-docs/opnet-study/`.
- Server toolchain: g++ 15.2, clang 21.1 + clang-tidy, cmake 4.2, ninja, 32 cores, 61 GB.
  Build: `cmake -S sim -B sim/build -G Ninja && cmake --build sim/build -j24 && ctest --test-dir sim/build -j8`.
  Both GCC and Clang builds pass (ASan/UBSan). TSAN: `-DNETLAB_SANITIZE=OFF -DNETLAB_TSAN=ON`.
- Mac side (may still be running when you read this): wave-2 workflow with 4 builders +
  4 reviewers in `.claude/worktrees/wf_b94c0188-c33-*`, branches `sim/process`,
  `sim/netmodel`, `sim/netaddr`, `sim/kernel-hardening`. They will be merged into
  `sim/foundation` and transferred here (bundle → `git fetch`).

## How waves are run
Claude Code `Workflow` tool (orchestrator): per module one builder agent in an isolated
worktree (`isolation: 'worktree'`, must `git reset --hard sim/foundation` if `sim/` missing,
then `git checkout -b sim/<module>`), followed by independent adversarial reviewer(s) that
rebuild, try to break it, spot-check ≥5 facts against the real OPNET install, and fix defects.
Owner asked for more parallelism: from wave 3 use many independent protocol modules at once
and 3 reviewers per module (lenses: correctness, determinism, OPNET fidelity). Server cap is
min(16, cores-2) = 16 concurrent agents.

## Repository layout and trunk (2026-12-10)

`main` is now this project's trunk and holds both products: `sim/` (the C++23 simulator) and
`lab/` with the Python tooling around it (the real-mode service that drives Mininet, FRR and OVS).
Everything `main` carried before is preserved, unchanged, on the branch `legacy/python-netlab`,
and the Python line's later work was merged in rather than dropped, so moving the trunk cost the
running service nothing. `origin` is the private repository `Baxrom0311/mininet_test`; the move
was a fast-forward, so no published history was rewritten.

Commit messages in this repository carry no attribution trailer and no co-author line. The
unpushed history was rewritten once to remove them, and `.git/hooks/commit-msg` strips them from
every future commit, including those made by agents in worktrees of this repository.

## Status (2026-12-12, after wave 6b)
28 modules on `main` (and on `sim/foundation`, which is kept in step with it): core, kernel, rng,
results, model, packet, netaddr, netmodel, process (waves 1-2), ethernet, arp, ip, udp, tcp,
apps, cli, validate (wave 3), rtesupport, rip, ospf, bgp, eigrp, isis, mpls, multicast (wave 4),
atm, framerelay, wireless (wave 5), plus the first two layers of the interface in sim/ui (wave
6a): sim/ui/core, which holds the editing rules and is Qt-free, and sim/ui/app/frame, the Qt 6
window, plus its first two editors (wave 6b): sim/ui/app/canvas, the project canvas, and
sim/ui/app/run, the run dialog and the results viewer, plus the two model editors (wave 6c):
sim/ui/app/node and sim/ui/app/process. 290 625 lines of C++ and headers in 1051 files, 3296 test
cases, 39 ctest suites, 50 documents in sim/docs (recounted 2026-12-17; the figures this paragraph
carried before were measured on 2026-12-12 and were stale by about 30 000 lines).
All 39 suites pass under GCC 15 + ASan/UBSan on the merged trunk (1053 s as of 2026-12-17), the interface
suites included: every one of them runs headless with QT_QPA_PLATFORM=offscreen, so a machine with
no display runs the whole tree. Configure with -DNETLAB_BUILD_UI=ON to get them; the default is
OFF and then the configure never calls find_package(Qt6), so the simulator still builds on a
machine with no Qt at all. Each wave-5 module was also run
by its own reviewers under Clang 21 + ASan/UBSan and GCC + TSAN on their branches; those two
toolchains have not been re-run on the merged trunk, and the module documents say so where they
quote a figure from a branch measurement.

### Wave 6b (2026-12-12): the first two editors, and a merge that created a defect
Six agents, same shape as 6a: a builder and two independent adversarial reviewers for each of two
pieces - the project canvas (`sim/ui/app/canvas`, `sim/docs/ui-canvas.md`) and the run dialog with
the results viewer (`sim/ui/app/run`, `sim/docs/ui-run.md`). 29 defects found, 27 fixed. Merged as
six pull requests, #77 to #82. Every agent took its own worktree, which is the 6a lesson held.

This is the wave that made the interface usable end to end, and that was checked by hand rather
than only by a test: `netlab pack sim/modules/model/tests/data/sample.json --out studio-check.nlm`
produced a 6160-byte file, `QT_QPA_PLATFORM=offscreen netlab-studio studio-check.nlm` opened it
with no diagnostic, and the negative control - 19 bytes of text named `.nlm` - was refused by name
("not an .nlm file (missing identifier)") and exited at once. The control is what makes the first
result mean anything.

The figures the cost lens produced, each measured on this machine and each a thing no test failed
on:

| | before | after |
|---|---|---|
| `Select all` + `Delete` on 5908 objects | 337 624 ms, 5908 undo entries | 6189 ms, 1 entry |
| a placement click into a 4000-node scope | 575 ms | 52 ms |
| one edit in a document 4000 subnets deep | 1631 ms | 39 ms |
| one edit in the run dialog | 875 ms | rebuilds only what changed |
| 100 open/edit/undo/redo/reload sessions | 2.57 GB, 80 000 leaked combo boxes | flat |

Two more the lens found that are not about speed at all: a destructor that ran against a
controller which had already gone - a segmentation fault in an optimised build and invisible to
ASan in the development one - and **Return in any text field of the run dialog saved the document
and started a simulation**, because the dialog's default button ate the keystroke.

**What is new this wave, and the reason the method is written down rather than just used: the
merge itself created a defect.** The cost review's "do not rebuild a widget that would come out
the same" put back the correctness review's "a refused edit must put the dialog back". Both
branches' suites passed; the correctness review's own case - `a refused edit puts the dialog back
from the model` - failed on the merged tree, `CHECK(after->checkState() == Qt::Checked)` reading
`0 == 2`. The fix was to name the invariant the optimisation had broken: each cache is a claim
about what the WIDGETS are showing, and that claim is false at exactly one moment, a refusal - so
`report_refusal` forgets every cache before it rebuilds. The same merge also restored an int64
overflow in the series plot that the correctness review had fixed, while renaming the variables
around it; the resolution took the cost review's names and the correctness review's arithmetic.
That is three merges in two waves where only a build and a run of the MERGED tree found the
defect, and it is why no branch's own green suite is accepted as evidence here.

One finding of this wave is about the reviews themselves: the canvas cost reviewer found the
frame's attribute sheet quadratic in the size of the model SCHEMA *and* found that the frame's own
cost test could not have seen it, because it grew the wrong dimension. A review that finds a
previous review's test inadequate is the only thing that catches a test which measures the wrong
axis.

### Wave 6a (2026-12-11): the interface's first two layers
Six agents: a builder and two independent adversarial reviewers for each of two pieces, one
reading for correctness and the editor contract, one for cost, scale, hostile input and lifetime.
38 defects found, 34 fixed on the branches; the remaining four are listed in the pieces'
documents. Merged as six pull requests, #68 to #73.

The layering is the decision everything else follows from. `sim/ui/core` is **Qt-free**: the
document, the command stack, every editing rule, hit-testing as geometry over the model, the
palette, the FSM <-> state-table codec, and the run driver. `sim/ui/app/frame` is the Qt 6 window,
and an editor's whole access to the document is three functions - `model()`, `validity()`,
`submit(command)`. There is no non-const `model::Model` anywhere an editor can reach, so "an
editor must not mutate the model" is not a rule an author has to remember; it is a thing the
types do not let them write. An edit the command set cannot express is a new command in
`sim/ui/core`, with its own tests, never a back door in the app layer.

What this wave's method produced that a single pass would not have:

- the two reviewers of a piece reached the **same defect independently** three times - a cyclic
  subnet parent chain hanging the editor (`QTreeWidgetItem::addChild` never returns once the item
  graph closes a cycle, verified against Qt 6.10.2 with two bare items and no NetLab code),
  `nan` typed into a double attribute making the document unsaveable, and the inspector's
  row-set check;
- **twice the two fixes corrected each other**, and in the row-set check either side alone
  reintroduced the other's defect;
- once git merged the two sides **silently and wrongly**: both suites passed on their branches
  and the merge did not compile, because one review added a caller of a helper while the other
  changed that helper's signature for speed. Only a build of the merged tree caught it;
- one review's test, written to PIN a defect it had left open because the fix belonged in the
  other layer, FAILED on the merge - because the other layer's reviewer had found the same defect
  from the inside and fixed it. The test now asserts the fix.

Nothing was measured in this layer before this wave, and the figures are the reason the
robustness lens exists: one click on an ordinary 2000-node project cost **35 ms**, a long list
attribute took **430 s** to show, and the attribute inspector was quadratic in the SIZE OF THE
MODEL SCHEMA - a cost that arrives with the model library rather than with anything the user did.
None of those failed a test.

### Wave 5 (2026-12-11): atm, framerelay, wireless
Nine agents: one builder and two independent adversarial reviewers per module, one reading for
reference fidelity and one for determinism, concurrency and cost. The reviewers found 86 defects
between them and fixed 57. Each module is self-contained - its own directory under sim/modules
and one document - so the three builders made no shared-file edits at all.

The method's result worth recording: **the two reviewers of a module arrived at the same defect,
independently, six times** - once in framerelay, four times in atm, twice in wireless - and
twice their fixes corrected each other when merged:

- framerelay: both found the Tc measurement interval being closed twice when a frame and the Tc
  timer land on the same picosecond. The determinism review's fix was taken (it adds a one-shot
  guard on the boundary), but its OTHER branch was wrong, and the fidelity review's own test
  caught it on the merged tree: an early, off-lattice timer moved the anchor into the future and
  skipped the real boundary ahead. Neither review alone would have found that.
- atm: both found that the connection lookup delay was never charged to a cell - `lookup_delay`
  had been a tested getter since the module was written while a switch configured
  `vc_lookup=6us` behaved exactly like one configured with zero. The determinism review's fix was
  taken because it saw that a cheap VP lookup started later can finish BEFORE an expensive VC
  lookup started earlier, so the n-th lookup interrupt need not belong to the n-th cell. Its
  `[[nodiscard]]` on `AtmBuilder::connect` then broke five setup calls in the fidelity review's
  own tests, which now assert the result rather than discard it.
- wireless: both found `wrap_azimuth` subtracting 360 in a loop - about 2.8 million iterations
  for a boresight of 1e9 degrees and non-terminating at 1e300, with nothing anywhere validating
  an orientation. And both found the same RNG key-space collision, from different directions.

The wireless fidelity reviewer's sentence about what it found is the one to keep in mind for
every module here: five of its six behavioural defects "were invisible precisely because the
module's own tests measured its own counters rather than what the reference reports".

Two pieces of the wave-5 task are NOT delivered, and both are one gap rather than three:
`netlab` CLI integration and `netmodel` node/link types for the new modules. The CLI instantiates
`netmodel::ProcessBehaviour` models while every protocol module in this tree is a
`process::Process` FSM, and no protocol module registers with the CLI today. It is an
architectural seam, not an ATM, Frame Relay or wireless omission, and it is the first thing to
settle before a scenario can be built from the command line. `sim/docs/atm.md` section 16 states
it as items 8 and 9.

Wave 4 ran 56 agents: 8 spec writers, 8 independent fact-checkers (201 corrections to the specs
before a line of code was written), then builder + 3 adversarial reviewers + fixer per module
(185 findings, 180 fixed).

Merge notes (tag `pre-wave4` is the base):
- `ip`: two branches solved "a routing protocol must receive its own control packets" differently.
  Resolved toward per-interface group membership, which is what the real model does
  (`ip_rte_default_mcast_addr_register` registers 224.0.0.1 on every multicast-enabled interface
  and 224.0.0.2 / 224.0.0.13 in addition on a multicast router). EIGRP now registers 224.0.0.10
  itself instead of relying on a blanket link-local delivery rule.
- `sim/docs/process-kp-coverage.md` is generated; each branch regenerated it against its own
  subset, so the union needed one more regeneration.

### Validation status (2026-12-10, after the six validation cases were integrated)
**Eleven validation cases, nine of them compared against the reference simulator.** Six case
branches were integrated into `sim/foundation` in this order: `eth-coax-collisions`,
`eth-switched-lan`, `ip-forward-chain`, `udp-app-throughput`, `rip-convergence`,
`ospf-convergence`; the `mm1-queue` capture is the seventh and is on branch
`sim/case-mm1-queue`, waiting to be merged with the two other case branches in flight. With
`eth-coax-bus-csmacd` and `tcp-transfer`, which were already here, the catalogue is:

| case | reference | verdict |
|---|---|---|
| `eth-coax-bus-csmacd` | reference simulator, 10 seeds | 4 pass |
| `eth-coax-collisions` | reference simulator, 20 seeds | **6 pass, 0 fail, 4 inconclusive** |
| `eth-switched-lan` | reference simulator, 10 seeds | 6 pass |
| `ip-forward-chain` | reference simulator, 10 seeds | 7 pass |
| `udp-app-throughput` | reference simulator, 10 seeds | 9 pass |
| `tcp-transfer` | reference simulator, 10 seeds | 8 pass |
| `rip-convergence` | reference simulator, 60 seeds, two channels | 72 pass |
| `ospf-convergence` | reference simulator, 10 seeds | 8 pass |
| `ptp-link-throughput-delay` | reference simulator, 10 seeds | 9 pass (7 until issue N-V2 closed on 2026-12-12) |
| `aloha-bus-collisions` | reference simulator, 24 seeds, three offered loads | 12 pass |
| `mm1-queue` | reference simulator, 60 seeds, and the M/G/1 closed form under all six | 6 pass |

Nothing is pending any more: every shipped case has a runner and an analytic reference.

**The one case that does not fully AGREE is `eth-coax-collisions`, and what is left of it is one
number.** Until 2026-12-10 our stations collided about 6.5x less often than the reference's at the
same offered load, the attempts per frame were 11 % and 44 % lower and the loaded-point frame delay
2.6x smaller, while the offered and carried traffic agreed to 0.3 %. The cause was isolated by the
audit (case notes section 10) and **fixed on 2026-12-11** in the ethernet module, against IEEE
802.3 clause 4.2.3.2.1 rather than against the reference's numbers: a station whose interframe gap
expires at the instant a carrier reaches its tap must transmit, because that instant is the end of
the gap's Part 2. Issue **E-V6** in `sim/docs/ethernet.md` has the clause, the rule and the tests;
case notes **section 11** has the before-and-after.

The collision counts went from -85 % to -2 %, the attempts per frame to -0.1 % and -1.0 %, the
light-load frame delay from the case's one `inconclusive` to a pass, and no band, seed, window,
reduction or reference file moved. **One residual is open**: the loaded-point frame delay is about
a tenth low - we now collide at the reference's rate and still deliver a frame sooner, so what
differs is how long a frame WAITS. Three candidates are ranked in case notes section 11, and
`Ethcoax.Deference Time (sec)` is the statistic that would separate them; adding it to the case is
the next piece of work.

**The deference model's own shape was tried against that residual on 2026-12-17 and did not close
it.** `eth_defer_v2` had two states where the reference's has seven, and it could not see the MAC's
frame-waiting wire, so its release at the end of an interframe gap was unconditional where the
reference's is a decision; it now has the seven states, both wires, the reference's meaning for
`Ethcoax.Frame Waiting` and the reference's running-total `Ethcoax.Deference Time (sec)` (section 2
of `sim/docs/ethernet.md`, "The coax deference process"). The loaded delay read -12.13 % against
-10.33 %, which at twenty seeds the case cannot distinguish from no change at all (the two 95 %
confidence intervals each contain the other's point estimate), and the summary moved from
`6 pass, 0 fail, 4 inconclusive` to `4 pass, 0 fail, 6 inconclusive` because two light-point lines
slipped inside their bands when a new statistic wire shifted same-time event ordering. **So the
next step on that residual is NOT another model change: it is more seeds, or a statistic that is
not the delay** - case notes section 13 has both measurements and the argument.

Two ctest gates, and the second one is a gate on that disagreement:
- `netlab_validate_suite` runs the ten agreeing cases over their full seed lists with
  `--require-pass 141` (= 9 + 6 + 12 + 4 + 6 + 7 + 8 + 9 + 72 + 8; it was 139 until N-V2 closed
  on 2026-12-12 and took `ptp-link-throughput-delay` from 7 statistics to 9). The cases are NAMED on the
  command line so that none can join or leave the gate silently. MEASURED: 572 s alone.
- `netlab_validate_case_eth_coax_collisions` runs the loaded coax case and asserts its exact
  summary line - `4 pass, 0 fail, 6 inconclusive, 0 without reference, 0 error` since 2026-12-17,
  `6 pass, 0 fail, 4 inconclusive` before it - through
  `PASS_REGULAR_EXPRESSION`, so any movement in either direction fails the test until someone
  updates the line with the case notes. It stays out of the suite gate while any comparison is
  unresolved: `run` exits 2 on an inconclusive verdict. MEASURED: 768 s alone before the E-V6 fix;
  after it, through ctest on a machine carrying six other agents, **2364 s under GCC and 1706 s
  under Clang** (3200 s for a standalone run at the top of that load). The case is intrinsically
  more expensive now that our stations collide, and its TIMEOUT is 7200 s because 2400 s was not
  enough under either compiler.

Other open disagreements the captures produced: **I-V2** (`sim/docs/ip.md`), **A-V1** (`sim/docs/apps.md`), **issues 14-16**
(`sim/docs/tcp.md`), **R-V2** (`sim/docs/rip.md`, R-V1 closed as not reproducible) and **O-V2**
(`sim/docs/ospf.md`). `sim/docs/validation.md` is the index: section 6 holds the four comparisons
written up inline, sections 14-17 the four that also established something about the capture route
(`ip-forward-chain`, `udp-app-throughput`, the OT routing-table channel with `rip-convergence`,
and `ospf-convergence`), and section 11 is the honest list of what is still not compared.

Two cross-branch constraints to know about:
- `ValidationCase::validate()` (from the RIP branch) refuses a case that has a reference scenario
  and an arithmetic seed list, because the reference's first random draw is affine in the seed
  (validation.md 12.1), unless the case fills in `seeds_arithmetic_ok` with the reason it cannot
  matter. Five integrated cases use the 1, 9001, 17001, ... list and now carry that reason; four
  of them can say "every compared statistic has zero spread on both sides", `tcp-transfer`
  bounds the one random term it has, and `eth-coax-collisions` and `ospf-convergence` cannot say
  it at all - they bound the effect instead and record the re-capture over a sampled seed list as
  an open item. `CaseCatalogue::add` drops an invalid case SILENTLY, so the catalogue test's id
  list is what catches this; it is worth knowing before debugging a vanished case.
- "no closed form" is declared in two places that have to agree: the reference file's
  `meta no-closed-form` line (which names the keys, so a statistic cannot go missing silently)
  and `StatTarget::no_closed_form` in the case. The flag cannot be set on a derived statistic -
  `validate()` refuses it - so rip-convergence's four convergence times are declared in the file
  only; the test asserts flag => declared, and not the converse.

### The reference simulator now runs, and the first comparison passes
Its VM had no C compiler, so no simulation had ever run. Visual C++ 2005 (VC8) was installed into
`C:\Visual8` and the Windows SDK headers/libraries into `C:\Visual8\VC\PlatformSDK`; the
repository builds and `op_runsim` works. Scenarios are created BY PROGRAM through External Model
Access (`op_mkema`), not in the GUI: the generators live in `~/netlab-oracles/opnet/ema/`, never
in this repo. `sim/validation/reference/eth-coax-bus-csmacd/opnet.ref` holds the first real
reference numbers (10 seeds), and `netlab-validate run eth-coax-bus-csmacd` reports 4 pass,
0 fail against them. `sim/docs/validation.md` sections 6 and 13 record what was measured.
**E-V5, E-V7 and E-V8 are FIXED (2026-12-10, branch `sim/ethernet-fidelity-fixes`)**: the three
shape differences the captures found inside statistics that no reduction compares - the coax `Load`
level, the station MAC's third `Traffic Received` row, and the end-of-run flush of the rate
statistics. All three are pinned by row, value and instant in
`sim/modules/ethernet/tests/test_stat_shape.cpp`, and no case's reduction had to change (every
reader in the tree uses `sum` or `sum-per-time`, both invariant under all three). The lesson they
share is still the standing one: **read a capture as a series before reducing it.**
ns-3 3.46 is installed on the server as a second, independent oracle; its probes also live
outside the repo (GPL), only numbers come in.

## Wave 6c (2026-12-17): authoring, and one defect the suite could not see

What this wave set out to do was close the author's side of the reference's workflow: in OPNET a
person sits down, makes a model, places its parts, writes the code inside a state, compiles it and
is shown the error on the state it belongs to. None of that existed here. All four changes were
built in parallel, each in its own worktree, and each was re-verified on the merged tree rather
than only on its branch.

**#105 - the code editor and where a compiler error lands.** One window per block, with its own
File and Edit menus, a line-number gutter, lexer colouring and a caret-line status bar, several
blocks open at once behind the diagram. The buffer has its own undo stack, so typing never reaches
the document's: an FSM command carries the whole previous state table, 334 KiB at 200 states, so
400 keystrokes on the document's stack would be 130 MB for one block. A test types ten characters
with real key events and requires `Document::can_undo()` to still be false; one Apply later it is
true, and one undo takes the whole block back. Open item 7 was decided: *all three* gestures commit
- Apply, focus loss, closing - and a refused commit never completes the gesture that asked for it,
so the buffer is never discarded in silence. A diagnostic is placed through the
`#line 1 "<origin>/<owner>.<kind>"` tags `generate()` already emits, so nothing is recomputed: the
quoted line *is* the author's line.

**#106 - creating, deleting and renaming models.** Nine commands in `sim/ui/core`. Each `Add`
checks only the name and hands the definition to the loader: `sim/modules/model` grew
`validate_process_model`/`validate_node_model`/`validate_packet_format`, implemented by the very
functions `model::validate` runs over a whole document, so there is no second copy of a rule to
drift. Deleting a referenced definition is **refused, not cascaded** - a cascade could not leave a
valid document in two of the three cases, a processor having to name a process model.

The find: **a process model's name also sits inside its own state table.** A rename that left it
behind produced a document that validates, saves and loads, and whose module finds no model at run
time - and `model::validate` cannot catch it, a state table being an opaque `Value` tree to it.

**#107 - module and state positions stored in the model.** `Module::{x,y,has_position}` (.nlm
format minor 1) and `StateDef::{x,y,has_position}` (fsm_version 3), moved by `MoveModule`/
`MoveState`, one undo entry per drag. The computed layouts are kept as the *starting* arrangement,
not a fallback, so there is never a model being drawn whose geometry is unknown. Open item 6 was
decided: the layout unit and the object's centre, clamped on write and only guarded on read
(clamping on read would change the bytes of a document nobody touched), optional per object so a
module added to an arranged 64-port switch is placed by the engine while its 192 neighbours keep
their places, and `Arrange automatically` kept because it is one undo entry that restores every
previous position including which objects had none. Measured: that 193-module switch is over
10 000 layout units wide under the band layout and under 1000 placed by hand.

**#108 - one declaration per shared format.** This one was not planned; it came out of checking an
open item. A format is found by name, several modules of one stack declare the same one, and each
of them yielded to whatever was registered first *without looking at it*. Where two declarations
disagreed the module that registered second wrote fields the registered format did not have,
`set_*` returned an error the call site discarded, and the reader read a field that had never been
set. A census of all of it: **21 names are declared by more than one module, 12 agreed and 9 did
not.** The `inet_*` pair was fixed, because that one lost a destination address in *both*
registration orders - which is the real reason BGP could not ride the real `ip` module, and not the
reason `sim/docs/bgp.md` gave. `FormatRegistry::add_shared` now refuses a disagreeing declaration,
and `netlab_format_agreement_tests` pins the remaining 7 by name, exactly in both directions.
See sim/docs/validation.md section 23.

Two things this wave is worth remembering for:

- **The open item was wrong about its own defect.** `bgp.md` said "`tcp` writes a string,
  `ip_encap` reads an integer". `ip_encap` had read either form all along; the fault was two
  different field *lists* under one name. An open item is a hypothesis, and this is the second time
  in two waves that reading the reference file settled one that a grep had mis-stated (the first
  was `atm.md` item 35).
- **A branch's own green suite is still not evidence, and this time it was the full suite that
  mattered.** #108 passed every fast suite and broke three slow ones: the same stand-in for
  `ip_encap` is copied in `tcp/tests`, `bgp/tests` and `validate/src`, all three read the address as
  an integer, and all three broke at once. One relay pattern, three copies.

## Next steps

**0a. The disagreement register (2026-12-18).** `sim/docs/reference-findings.md` holds 42 open
disagreements with the reference, found by five readings of its C the day the clean-room rule was
lifted, and `netlab_reference_findings_tests` holds the file to its own count so the list can only
shrink. Three entries are verified by hand; the rest are one reading's claim, and two claims made
the same day with equal confidence were wrong -- so **verify before acting**. Worst first: I1 (LLQ
drops everything past the congestion threshold), A2 (the CLP thresholds are nested percentages and
our defaults invert the ordering), A1 (strict priority where the reference's default is round
robin), I2 (recursive next hops rejected outright), B3 (a withdrawn redistributed route is never
withdrawn from peers). Closing one means deleting its entry, lowering the count and landing the
behaviour test, in one change.

**0b. The rest of the modules.** Five of twenty-eight were read. `tcp`, `rip`, `eigrp`, `mpls`,
`arp`, `apps`, `framerelay`, `multicast`, `wireless`, `udp`, `rtesupport` and the `process`/`kernel`
KP layer have not been. Five modules produced 43 findings; the register is not the measure of how
far this project is from 1:1, only of how far the part that has been read is.
0. **The devices (2026-12-18).** The reference's 404 node models can now be read mechanically --
   `Ema_Model_Code_Gen` emits a program that recreates any model, and the extractor under
   `~/netlab-oracles/opnet/ema/` turns that into the module list, each module's process model, the
   stream wiring with both indices, the statistic wires and the transceiver channel counts.
   Thirty-one devices are read and recorded in `sim/docs/node-models.md`. They confirmed
   `spec-ethernet-arp.md`'s ethernet node structure except for one line that was wrong -- the
   MAC's transceiver streams are index 2, not 0, now fixed in the builder and pinned by a test --
   found a second and bigger disagreement in Frame Relay, and left one question open
   (`ethernet_station_adv`'s four transceiver channels). Four pieces of work follow, in this order:
   - **The FRAD's stream layout.** `fr_access` reads `op_intrpt_strm()` with the higher layer on
     stream 0 and port *p* on stream *p*+1; `fr4_station_adv` has port *p* on stream *p* and the
     application on stream N, the port count. The index is load-bearing here -- the process model
     reads the number rather than discovering what is at the far end -- so the model and the
     builder change together. See `node-models.md` section 4a, and do not trust `framerelay.md`
     section 2 on this point until it is done.
   - **The thirteen missing process models**, worst first: `dhcp_mgr` (needed by eleven of the
     thirty-one), `server_mgr` (six), `oms_resource_manager` (six), `igrp` (five),
     `ip_system_management` (five), `legacy_protocols` (four), `rrp_mgr` (three), then the four
     media models `fddi_mac_v4`, `tr_mac_op_v2`, `fddi_hub_proc` and `tr_hub_proc`, and
     `ip_vpn_config`. Note that `fddi16_switch_adv` and `tr16_switch_adv` run our own
     `bridge_dispatch_v2` as their switch module and differ only in the per-port MAC, so those two
     devices want a MAC from us and not a switch. The `ams_*` and `frms_*` names in the census are
     our own naming of layers we do implement, not absences.
   - **Extend the node agreement test.** It exists: the `[node]` cases of `netlab_ethernet_tests`
     (`tests/test_node_agreement.cpp`) pin `ethernet4_hub_adv`, `ethernet4_switch_adv` and
     `ethernet_station_adv` module for module, stream for stream and wire for wire, in both
     directions, and a fourth case holds `ethcoax_station_adv`'s fixed numbering apart. Every
     further device wants the same treatment; `process::Network` already exposes all of it
     (`objects_of`, `module(id)->attrs().process_model`, `stream(id)->attrs`).
   - **The remaining 373 node models**, and the promoted attributes field by field: a device's
     configuration surface is 84 attributes on the ethernet gateway and 87 on the layer-3 switch,
     and those are counted but not yet extracted.
1. ~~**The loaded coax operating point.**~~ **DONE 2026-12-10, it disagreed, and the disagreement
   was FIXED on 2026-12-11 - see the E-V6 paragraph above; what follows is why the case was built
   and what it found, which is still the record.**
   `eth-coax-collisions` compares two loaded operating points (about 30 % and 69 % of the channel)
   over 20 paired seeds against the scenario `NLCOL-load2`, built by `NLCOLgen.em.c`. The traffic
   offered and the traffic carried agree to within 0.3 %; the collision count is 6.5x lower on our
   side at both loads, the attempts per frame are 11 % and 44 % lower, and the loaded-point frame
   delay is 2.6x smaller. Isolated to a three-station scenario and written up as issue **E-V6** in
   `sim/docs/ethernet.md`: two stations that defer to the same frame collided in our model only
   when they were equidistant from the transmitter, because a carrier arriving at a tap at the
   exact instant that station's deference expired won the same-timestamp tie and suppressed its
   transmission. (The medium was NOT at fault: it does carry the per-tap propagation delay, which
   the audit established by measurement after an earlier wording of the issue said otherwise.)
   **FIXED 2026-12-11 against IEEE 802.3 clause 4.2.3.2.1**, which decides that instant outright:
   a carrier arriving inside the first part of the interframe gap is deferred to, one arriving in
   the second part is not, and at the gap's expiry transmission begins independent of carrier
   sense. The collision count went from 85 % low to 2.05 % and 1.90 % low, and the case from
   4 pass / 5 fail / 1 inconclusive to **6 pass / 0 fail / 4 inconclusive**. What is left is the
   loaded-point frame delay, about a tenth low and inside its band: we now collide at the
   reference's rate, so what differs is how long a frame WAITS, not how often it fails. The
   statistic that separates the three candidates is still `Ethcoax.Deference Time (sec)`, which
   both sides register and which our deference process now writes the way the reference writes it.
   **Taking the deference model to the reference's seven states (2026-12-17) did not close this**,
   and the case at twenty seeds cannot tell that attempt's result from no change - see the
   paragraph above.
2. **Every case now has a reference scenario.** The three that were open closed on 2026-12-10
   and -11, and each left something behind that the next scenario builder needs:
   - `ptp-link-throughput-delay` settled the naming question for link statistics: a duplex
     point-to-point link's statistic is `<subnet>.<link> [<channel>].<group>.<statistic> -->`,
     with the arrow (one space, two hyphens, '>') appended after the statistic and the channel
     index on the link component. `-> ` is rejected outright. It also found N-V1 and N-V2 in
     netmodel. **Both are now closed** - N-V1 on 2026-12-11, N-V2 on 2026-12-12 - and N-V2 is the
     one that was a DECISION rather than a defect: `queuing delay (sec)` is the wait plus the
     transmitted packet's own transmission time, written at that packet's last bit, which was
     measured on the reference at a loaded operating point with a random packet size (1.8e-15 s
     over 30 406 packets, against 1.24e-3 s for the nearest alternative definition) and which this
     project adopted. The statistic is now the same quantity on both sides and the case compares
     it under `mean` and `max`.
   - `aloha-bus-collisions` agrees on all twelve of its comparisons and is the case that
     BOUNDED E-V6: on transmit-only stations, which never defer, our destroyed receptions per
     offered packet match the reference's to 0.07 % at all three loads, against the 0.149/0.155
     ratio the coax case reported. That is what located the defect in deference, and the fix
     landed there. It also completed E-V9.
   - `mm1-queue` is the first scenario of the project to BUILD a node model rather than
     instantiate one, because no installed node model has an autonomous-service FIFO. It also
     corrected its own closed form: both sides round the drawn packet size up, so the queue is
     M/G/1 and Pollaczek-Khinchine applies, 0.159 % above the M/M/1 idealisation. And it found
     P-V1 in process.
   What remains is not capture but re-capture: see item 3.
3. **Two captures should be re-made over a sampled seed list**, not an arithmetic one:
   `eth-coax-collisions` and `ospf-convergence` are the two cases whose compared numbers have a
   real spread AND whose seeds sit on a ladder, which is a lattice of the reference's first draw
   (validation.md 12.1). Each one bounds the effect in its `seeds_arithmetic_ok` and neither can
   exclude it. `rip-convergence` already did this once - its 60-seed non-lattice list is the
   recipe - and `seed_order_check` now flags a sweep at capture time.
4. Wave 4: routing protocols (OSPF, RIP, BGP, then IS-IS, EIGRP, MPLS, multicast) through the
   route-installation interface the ip module exposes.
5. Wave 5: ATM/Frame Relay/wireless, Qt 6 desktop UI, then SDN (S1 OpenFlow switch model,
   S2 real Ryu/os_ken bridge in real time, S3 ONOS, S4 virtual-time lockstep).
6. Keep the `sim/docs/*.md` specs and `process-kp-coverage.md` in step with the code.
   Each module's own open items are listed at the end of its doc; the wave-3 reviewers left 54
   of them (documented limits, not defects).
