# NetLab sim — contract for all contributors (humans and agents)

Goal: a from-scratch C++23 discrete-event network simulator with OPNET-class functionality.

## Using the reference's source (changed 2026-12-18)
Until 2026-12-18 this section was a clean-room rule: no OPNET file could enter the repository, and
behaviour had to be re-implemented from observation alone. The owner has lifted it, stating that
Riverbed/OPNET has permitted this project to use OPNET Modeler's code and asking for that
permission to be exercised in full. The provenance of the permission is recorded here rather than
assumed, so that a later reader knows exactly what the basis is.

**What is now allowed.**
- Read the reference's source without restriction and use it as the basis for our code. The old
  list of "what may be learnt" (state names, transitions, attributes, defaults, statistic names,
  packet field layouts, pipeline-stage ordering - "that list is exhaustive on purpose") is
  withdrawn. It was a clean-room boundary and there is no longer one.
- Copy reference files into the repository, adapt them, and modify them freely.
- Quote reference code in commit messages, pull requests and comments.

**What does NOT change, and must not be assumed to.**
- **The third-party section below stands exactly as written.** Riverbed can permit the use of
  Riverbed's code and nothing else. ns-3 (GPLv2), OMNeT++, INET (LGPL), FRR/BIRD/Quagga and the
  Linux kernel are still forbidden as sources, and the permissive-only
  `sim/third_party/<name>/` rule still governs everything that is neither ours nor OPNET's.
- Qt 6 Widgets stays LGPL, dynamically linked and confined to `sim/ui/app`. Qt Charts is refused.
- `sim/docs/validation.md` is untouched: a figure still has to come from a run on this machine and
  say which build, and determinism is still bit-identical across thread counts and partitionings.
  Ported code is held to the same tests as our own, and much of it will not pass them unchanged -
  the reference's kernel is not ours (see the porting note below).

**What this requires of every contributor.**
- **Mark the provenance of anything taken from the reference.** A file copied in keeps a header
  saying where it came from; a function adapted from reference code says so in a comment above it.
  This is not a licence formality. It is the only way to answer, later, which parts of this product
  are our own work, and what would have to be rewritten if the permission's scope turns out
  narrower than understood. Once the two are mixed without marks, that information is not
  recoverable.
- `sim/tools/opnet/cleanroom_scan.py` is kept, and its meaning changes: it is no longer a gate that
  must report zero, it is an **inventory**. Run it to see what overlaps the reference and to check
  that the overlap is declared, not to prove there is none.

**Porting note, because "copy the code" does not mean "paste the code".** The reference's C is
written against the reference's kernel - its KPs, its `Objid`, `Packet*` and `List*`, its memory
model and its FSM macros. Pasted into this tree it does not compile, and if it were made to
compile it would silently carry a different kernel's semantics with it. Use it as the authority on
*what* the model does - the arithmetic, the orderings, the thresholds, the defaults - and write
that into our kernel, with the provenance marked. The 43-entry disagreement register produced by
the first reading (2026-12-18) is the worked example of the difference.

Two decisions made under the old rule are NOT reverted by this one:
- `FsmDef::state_vars` and `temp_vars` describe what OUR class holds, in our names and our types
  (2026-12-17, `sim/docs/model-authoring.md`). It was argued as a clean-room consequence but
  stands on its own: 47 of those entries once named types this repository does not contain.
- Our own naming of layers we implement differently (`atm_switch`/`atm_uni` against the reference's
  twenty `ams_*`; `fr_access`/`fr_switch` against its five `frms_*`) is a design decision. Revisit
  it on its merits if the reference's split turns out to be better, not because copying is allowed.

## Third-party and open-source code (non-negotiable)
Other simulators and stacks are mature and tempting. The rule is: **study and test against them,
never copy from them.**
- **Never** take code, model code or documentation text from ns-3 (GPLv2), OMNeT++ (Academic
  Public License, commercial use needs OMNEST), INET (LGPL), FRR/BIRD/Quagga, the Linux kernel or
  any other copyleft project. Copying would force this product to be released under their licence
  or make it unlicensable. Reading them for understanding carries the same clean-room discipline
  as OPNET: facts yes, expression no.
- Permissively licensed sources (BSD, ISC, MIT, Apache-2: FreeBSD's stack, lwIP, OpenBGPD,
  Open vSwitch) may be used ONLY as isolated files under `sim/third_party/<name>/` with the
  upstream licence text kept verbatim, listed in the module's docs, and never merged into our own
  model code. Even then, prefer our own implementation wherever OPNET parity constrains the
  behaviour: their code is correct for the real world, not identical to OPNET's model.
- What IS free to take from anywhere: protocol facts from RFCs and IEEE/ITU standards, known-answer
  test vectors, and the *knowledge* of edge cases their bug trackers document. Turn those into our
  own tests.
- Open simulators are valuable as an independent oracle: running ns-3 or OMNeT++/INET on the server
  and comparing aggregate numbers is allowed and encouraged (see sim/docs/validation.md). Running
  them is not copying them.

### Dependencies outside the standard library
Until the desktop interface, this product depended on nothing but C++23 and Catch2 (tests only).
It now depends on one more thing, and the decision is recorded here rather than left to be
inferred from a CMake line:

- **Qt 6 Widgets**, for `sim/ui/app` only, under **LGPL v3**, **dynamically linked against the
  system Qt**. Not vendored, not statically linked, and no file of Qt's source is copied into
  this tree. LGPL v3's reciprocity attaches to Qt itself: because we link dynamically and modify
  nothing, this product's own source is unaffected, and a user who wants to replace the Qt it
  runs against can.
- Nothing from Qt may cross into `sim/ui/core` or into any module under `sim/modules/`. The
  engine, the model and every protocol must build and pass their whole test suite with Qt absent,
  which is also the state of the build server at the time of writing. `-DNETLAB_BUILD_UI=ON`,
  default OFF, is what adds it.
- The next dependency proposed gets the same treatment: named here, with its licence, with why
  the standard library will not do, and with the boundary it is not allowed to cross.

## Layout
`sim/modules/<name>/{CMakeLists.txt, include/netlab/<name>/, src/, tests/}`.
Root CMake auto-adds every module. Each module defines library `netlab_<name>` and tests
`netlab_<name>_tests` (Catch2). Touch only your own module (plus a new `docs/<name>.md`).
Depend on other modules only through their public headers. `core` is shared (SimTime).

## Engineering rules
- C++23, no modules, no exceptions across module APIs (use std::expected), no raw owning pointers.
- Builds with -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror and ASan+UBSan by default.
  Also must pass with -DNETLAB_SANITIZE=OFF -DNETLAB_TSAN=ON where threads are involved.
- Determinism: same seed => bit-identical results, independent of thread count and platform.
  No wall-clock, no unordered_* iteration in anything that affects results, no std::random_device,
  no std::hash-dependent ordering, no floating-point-order dependence across threads.
- Time is `netlab::SimTime` (int64 picoseconds). Doubles only at the API edge.
- Event ordering key: (time, priority, source_id, sequence_no) — total order.
- Every feature ships with tests (theory/analytic where possible). No feature is "done" untested.
- Commit on your own branch with small, descriptive commits. Never push. Never touch main.

## The reference installation: what is actually in it
A real OPNET Modeler 14.5 installation is on the server. Everything in it may be read and used
(see the section above). Measured 2026-12-18, the extraction at `~/opnet_std/std/` holds:

| extension | files | size | what it is |
|---|---|---|---|
| `.ex.c` | 383 | 15 MB | hand-written C: the algorithms, the pipeline stages, the utilities |
| `.pr.c` | 172 | 16 MB | generated process-model C - FSM tables, enter/exit executives, `#define NAME op_sv_ptr->NAME` |
| `.h` | 525 | 3 MB | headers: types, constants, inter-module interfaces |
| `.pr.m` | 353 | 32 MB | the editable process models (172 of them also present as `.pr.c`) |
| `.nd.m` | 404 | 37 MB | node models, binary - read with `Ema_Model_Code_Gen`, see `sim/docs/node-models.md` |
| `.pk.m` | 205 | 1 MB | packet formats |
| `.ic.m` | 138 | - | ICI formats |

Read the `.ex.c` files first: they are hand-written rather than generated, and they hold the
arithmetic.

**The format files are readable too (found 2026-12-18).** `strings -n 1 <file>.ic.m`, and the same
on a `.pk.m`, render one record per attribute or field — an ICI attribute as
`@@@<name>@<type>@<default>@<flag>@`. That settles two things the C alone only hints at, and both
turned out to be defects on our side (findings K1 to K4 in `sim/docs/reference-findings.md`): an ICI
attribute carries a **declared default**, so `op_ici_create` does not hand the model zeroes, and an
*empty* default is a third state meaning "no value until written"; and a packet field carries a
**declared initial set/unset state and a declared size**, which may be `0` or `inherited`, so
`op_pk_nfd_is_set` is a flag rather than a test against zero and `op_pk_bulk_size_set` adds to the
field sizes instead of replacing them. `sim/docs/process.md` §1 records that the `.pr.m` layout was
decoded; these two were not read until a defect sent somebody looking, and one of them was already
sending every TCP datagram in this tree with a TTL of zero out of interface 0. Read the format file
before porting a model that creates an ICI or writes a packet field.

**Do not assume a library is unreadable.** Two of this project's own open items were recorded as
unsettleable "because the reference computes them inside a library that ships as a header and a
binary" (`sim/docs/atm.md`, the queue-delay jitter and the EFCI threshold). That is false:
`~/opnet_std/std/utilities/oms/` holds **48 `.ex.c` files, 1.9 MB of source**, `oms_qm.ex.c` among
them at 185 KB with the round-robin queue-select table in plain sight - and the EFCI threshold is
not even there, it is in `ams_tm_support.ex.c`. Check before concluding something cannot be known.
Earlier waves lost work to this assumption.

Access details:
- Server (flaky SSH, retry up to 5x with `sleep 4`): `sshpass -p 0 ssh -o StrictHostKeyChecking=no user@100.73.187.66`.
  Standard model library extracted at `~/opnet_std/std/<protocol>/` (.pr.m process models, .nd.m node
  models, .lk.m link models, .pk.m packet formats, .ps.c pipeline stages, .ex.c external code, include/*.h).
  `strings`, `grep` and `xxd` still work on the binary `.m` files. The `state_vars` / `temp_vars`
  convention stays as decided on 2026-12-17 (see the section above and sim/docs/model-authoring.md).
- Windows VM with OPNET GUI/CLI: `~/bin/winrun '<cmd.exe command>' [timeout_s]` on the server, e.g.
  `winrun 'dir "C:\Program Files\OPNET\14.5.A\sys\pc_intel_win32\bin"'`.
- Study notes: /Users/baxrom/ish_full/mininet_test/docs/opnet-study/*.md (local, untracked).
Record what you learned in sim/docs/<module>.md (state machine tables, attribute lists, formulas),
and cite the reference file and line you took it from, so the next reader can check it rather than
trust it. The first reading found two of this project's own recorded "facts" to be wrong
(`atm.md` F12, `spec-ethernet-arp.md` section 2); a citation is what makes that findable.

## Building on the server (32 cores shared by many agents)
Use Ninja and at most `-j8` per agent: `cmake -S sim -B sim/build -G Ninja && cmake --build sim/build -j8 && ctest --test-dir sim/build -j4 --output-on-failure`.
Both GCC 15 (default) and Clang 21 (`CC=clang CXX=clang++`, separate build dir) must pass.
