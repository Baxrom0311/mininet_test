# NetLab sim — contract for all contributors (humans and agents)

Goal: a from-scratch C++23 discrete-event network simulator with OPNET-class functionality.

## Clean-room rule (non-negotiable)
OPNET (Riverbed) code, headers, model files and documentation text are proprietary.
Never copy or transliterate them. Study behaviour (public docs, observable results, RFCs/standards),
then implement independently. No OPNET file may be added to this repo. Reference notes live
outside the repo (docs/opnet-study, untracked). Do not paste long excerpts of them into code/comments.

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

## Studying the real OPNET (reference only)
A real OPNET Modeler 14.5 installation exists for behavioural study. Access is READ-ONLY and for
understanding, never for copying:
- Server (flaky SSH, retry up to 5x with `sleep 4`): `sshpass -p 0 ssh -o StrictHostKeyChecking=no user@100.73.187.66`.
  Standard model library extracted at `~/opnet_std/std/<protocol>/` (.pr.m process models, .nd.m node
  models, .lk.m link models, .pk.m packet formats, .ps.c pipeline stages, .ex.c external code, include/*.h).
  Use `strings`, `grep`, `xxd` to learn state names, transitions, attributes, defaults, statistic names,
  packet field layouts and pipeline-stage ordering. That list is exhaustive on purpose. A
  **declaration** is not on it: a state-variable block is C in the reference's own header types and
  identifiers, so `FsmDef::state_vars` and `temp_vars` describe what OUR class holds, in our names
  and our types (decided 2026-12-17; see sim/docs/model-authoring.md).
- Windows VM with OPNET GUI/CLI: `~/bin/winrun '<cmd.exe command>' [timeout_s]` on the server, e.g.
  `winrun 'dir "C:\Program Files\OPNET\14.5.A\sys\pc_intel_win32\bin"'`.
- Study notes: /Users/baxrom/ish_full/mininet_test/docs/opnet-study/*.md (local, untracked).
Record what you learned as behaviour specs in your own words in sim/docs/<module>.md
(state machine tables, attribute lists, formulas). Never commit OPNET text, code or files.

## Building on the server (32 cores shared by many agents)
Use Ninja and at most `-j8` per agent: `cmake -S sim -B sim/build -G Ninja && cmake --build sim/build -j8 && ctest --test-dir sim/build -j4 --output-on-failure`.
Both GCC 15 (default) and Clang 21 (`CC=clang CXX=clang++`, separate build dir) must pass.
