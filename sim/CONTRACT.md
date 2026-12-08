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
