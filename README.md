# NetLab

A **discrete-event network simulator written from scratch in C++23**, reaching for the
feature set of a full commercial simulator while keeping every line its own. Everything
lives under [`sim/`](sim/).

[![License](https://img.shields.io/badge/license-Apache--2.0-blue.svg)](LICENSE)
![C++23](https://img.shields.io/badge/C%2B%2B-23-00599C.svg)
![Tests](https://img.shields.io/badge/tests-3296-success.svg)

*O'zbekcha README: [README.uz.md](README.uz.md)*

---

## What it is

| | |
|---|---|
| **Modules** | **28** — `core`, `kernel`, `rng`, `results`, `model`, `packet`, `netaddr`, `netmodel`, `process`, `ethernet`, `arp`, `ip`, `udp`, `tcp`, `apps`, `cli`, `validate`, `rtesupport`, `rip`, `ospf`, `bgp`, `eigrp`, `isis`, `mpls`, `multicast`, `atm`, `framerelay`, `wireless` |
| **Code** | **290,625 lines** of C++23 across 1,051 files |
| **Tests** | **3,296 test cases**, **39** `ctest` suites — all passing under GCC 15 with ASan/UBSan |
| **GUI** | **6** libraries — `sim/ui/core` (Qt-free editing layer), plus Qt 6 window frame, project canvas, run dialog + results view, node model editor, process model editor |
| **Docs** | **50** specifications in [`sim/docs/`](sim/docs/) |
| **Validation** | **11** cases, every one compared against real reference-simulator runs |

The GUI works end to end: edit a network, run it, inspect results.

## Architecture

- **Time** — `int64` picoseconds. The event key is `(time, priority, source, sequence)`, so
  ties are never left to chance.
- **Kernel** — partitioned conservative parallel DES with YAWNS windows. Results are
  **bit-identical for any partition count and any thread count**. That is a contract, and
  tests enforce it.
- **Randomness** — every process owns its RNG stream. There is no global generator.
- **Models** — FSM table plus bound executors, through an `op_*` kernel-procedure layer
  ([coverage table](sim/docs/process-kp-coverage.md)).
- **Packets** — formats with declared field widths; size is computed from the format.
- **Results** — binary log written once, read back via `mmap`.

## Build and test

```bash
cmake -S sim -B sim/build -G Ninja
cmake --build sim/build -j8
ctest --test-dir sim/build -j4 --output-on-failure
```

The tree builds with `-Werror`, and ASan/UBSan are on by default. Extra configurations:

```bash
# Clang
cmake -S sim -B sim/build-clang -G Ninja -DCMAKE_CXX_COMPILER=clang++

# Thread sanitizer
cmake -S sim -B sim/build-tsan -G Ninja -DNETLAB_SANITIZE=OFF -DNETLAB_TSAN=ON
```

## Validation — the part that matters

A simulator does not get to validate itself. Each case is compared **three ways**: against a
closed-form result where one exists, against **real reference-simulator runs**, and against us.
Comparison runs across many seeds using a Welch t-test and a TOST equivalence interval; where
both sides are deterministic, an exact `|d| ≤ Δ` check is used instead.

```bash
./sim/build/modules/validate/netlab-validate list
./sim/build/modules/validate/netlab-validate run eth-coax-bus-csmacd
```

**Disagreements are not hidden here — they are locked in.** The `eth-coax-collisions` case
**deliberately** reports `4 pass, 5 fail, 1 inconclusive`, and the `ctest` gate requires exactly
that line: our stations collide about 6.5× less often than the reference does (open defect
**E-V6**), and if someone "fixes" the number to make it green, the test fails.

Open disagreements are documented: **E-V5** (shape of the `Load` statistic), **E-V6**
(collision frequency), **E-V7** (rows recorded on receive), **E-V8** (end-of-run flush). Details
in [`sim/docs/validation.md`](sim/docs/validation.md) and [`sim/docs/ethernet.md`](sim/docs/ethernet.md).

Start here: [`sim/HANDOFF.md`](sim/HANDOFF.md).

## Known architectural seam

New protocol modules are **not** reachable through the `netlab` CLI. The CLI builds
`netmodel::ProcessBehaviour` models, while every protocol module in the tree is a
`process::Process` FSM, and today no protocol module registers with the CLI. This is not an ATM
or wireless shortcoming but a general seam, and it has to be resolved before scenes can be built
from the command line.

## Repository layout

| Path | What |
|---|---|
| `sim/modules/` | 28 modules: kernel, time, RNG, results, model format, protocols |
| `sim/ui/` | interface: `core/` (Qt-free editing layer) and `app/` (Qt 6 window and editors) |
| `sim/docs/` | specifications — one per module and one per validation question |
| `sim/validation/` | reference comparison: cases and `.ref` files |
| `sim/tools/` | helper tools, including the `CONTRACT.md` rule checker |
| `CLAUDE.md` | rules for working in this repository |

Nothing else sits at the root of `main`. That is deliberate.

## Branches

- **`main`** — the simulator trunk. Every change arrives through a pull request.
- **`legacy/python-netlab`** — the full, working home of NetLab Real Mode (Mininet/FRR/OVS,
  studio, analytics, ml). On 2026-12-12 the entire Python line moved there from `main`.
- **`sim/foundation`** — integration branch for simulator work, kept level with `main`.
- **`mac/*`**, **`wip/*`** — archived branches.

## A note on the reference simulator

Behaviour is rebuilt **from scratch**. No line is copied: a real installation is used only to
*learn from* — state machines, attributes, formulas, statistic names, i.e. **facts** — while the
code and the prose are entirely our own. The rules are written down in
[`sim/CONTRACT.md`](sim/CONTRACT.md) and are not bent.

## License

[Apache-2.0](LICENSE)
