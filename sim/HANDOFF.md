# NetLab sim — session handoff (2026-12-08)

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

## Status (2026-12-09)
Waves 1 and 2 are merged into `sim/foundation`: modules core, kernel, rng, results, model,
packet, netaddr, netmodel, process. Every module went through one builder plus three
independent adversarial reviewers (correctness, determinism/performance, OPNET fidelity and
clean-room) and a fixer. All 10 test suites pass under GCC 15 + ASan/UBSan, Clang 21 +
ASan/UBSan and GCC + TSAN.
`sim/docs/` also holds fact-checked OPNET behaviour specs for the next wave:
spec-ethernet-arp.md, spec-ip-icmp.md, spec-tcp.md, spec-udp-apps.md (~5500 lines).

## Next steps
1. Wave 3 (running): ethernet, arp, ip, udp, tcp, apps, cli, validate. Protocol models are
   written as process models on `netlab::process` (FSM + op_* KPs), not ad-hoc C++ classes.
2. Wave 4: routing protocols (OSPF, RIP, BGP, then IS-IS, EIGRP, MPLS, multicast) through the
   route-installation interface the ip module exposes.
3. Wave 5: ATM/Frame Relay/wireless, Qt 6 desktop UI, then SDN (S1 OpenFlow switch model,
   S2 real Ryu/os_ken bridge in real time, S3 ONOS, S4 virtual-time lockstep).
4. Keep the `sim/docs/*.md` specs and `process-kp-coverage.md` in step with the code.
