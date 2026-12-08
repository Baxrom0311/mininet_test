# NetLab sim — contract for all contributors (humans and agents)

Goal: a from-scratch C++23 discrete-event network simulator with OPNET-class functionality.

## Clean-room rule (non-negotiable)
OPNET (Riverbed) code, headers, model files and documentation text are proprietary.
Never copy or transliterate them. Study behaviour (public docs, observable results, RFCs/standards),
then implement independently. No OPNET file may be added to this repo. Reference notes live
outside the repo (docs/opnet-study, untracked). Do not paste long excerpts of them into code/comments.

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
  packet field layouts and pipeline-stage ordering.
- Windows VM with OPNET GUI/CLI: `~/bin/winrun '<cmd.exe command>' [timeout_s]` on the server, e.g.
  `winrun 'dir "C:\Program Files\OPNET\14.5.A\sys\pc_intel_win32\bin"'`.
- Study notes: /Users/baxrom/ish_full/mininet_test/docs/opnet-study/*.md (local, untracked).
Record what you learned as behaviour specs in your own words in sim/docs/<module>.md
(state machine tables, attribute lists, formulas). Never commit OPNET text, code or files.

## Building on the server (32 cores shared by many agents)
Use Ninja and at most `-j8` per agent: `cmake -S sim -B sim/build -G Ninja && cmake --build sim/build -j8 && ctest --test-dir sim/build -j4 --output-on-failure`.
Both GCC 15 (default) and Clang 21 (`CC=clang CXX=clang++`, separate build dir) must pass.
