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

## Status (2026-12-10, after wave 4)
25 modules on `sim/foundation`: core, kernel, rng, results, model, packet, netaddr, netmodel,
process (waves 1-2), ethernet, arp, ip, udp, tcp, apps, cli, validate (wave 3), rtesupport, rip,
ospf, bgp, eigrp, isis, mpls, multicast (wave 4). ~713k lines of C++, 2269 test cases,
27 ctest suites, 37 documents in sim/docs (47k lines).
All 27 suites pass under GCC 15 + ASan/UBSan, Clang 21 + ASan/UBSan and GCC + TSAN.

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

### The reference simulator now runs, and the first comparison passes
Its VM had no C compiler, so no simulation had ever run. Visual C++ 2005 (VC8) was installed into
`C:\Visual8` and the Windows SDK headers/libraries into `C:\Visual8\VC\PlatformSDK`; the
repository builds and `op_runsim` works. Scenarios are created BY PROGRAM through External Model
Access (`op_mkema`), not in the GUI: the generators live in `~/netlab-oracles/opnet/ema/`, never
in this repo. `sim/validation/reference/eth-coax-bus-csmacd/opnet.ref` holds the first real
reference numbers (10 seeds), and `netlab-validate run eth-coax-bus-csmacd` reports 4 pass,
0 fail against them. `sim/docs/validation.md` sections 6 and 13 record what was measured.
Open disagreement E-V5 (sim/docs/ethernet.md): their `Ethcoax.Load` is a level held for the frame
transmission time, ours is an impulse. Invisible to sum/mean, 100% wrong under time-average,
which is the default capture mode of their shipped probes. Our spec says it wrongly too.
ns-3 3.46 is installed on the server as a second, independent oracle; its probes also live
outside the repo (GPL), only numbers come in.

## Next steps
1. ~~**The loaded coax operating point.**~~ **DONE 2026-12-10, and it disagrees.**
   `eth-coax-collisions` compares two loaded operating points (about 30 % and 69 % of the channel)
   over 20 paired seeds against the scenario `NLCOL-load2`, built by `NLCOLgen.em.c`. The traffic
   offered and the traffic carried agree to within 0.3 %; the collision count is 6.5x lower on our
   side at both loads, the attempts per frame are 11 % and 44 % lower, and the loaded-point frame
   delay is 2.6x smaller. Isolated to a three-station scenario and written up as issue **E-V6** in
   `sim/docs/ethernet.md`: two stations that defer to the same frame collide in our model only
   when they are equidistant from the transmitter, because the medium signals carrier with no
   propagation delay and wins the same-timestamp tie against the expiring deference timer. It is
   quantified and deliberately NOT fixed - that is the ethernet module's work, under its own
   tests, and it should be judged against 802.3 rather than against the reference's numbers.
   The next thing that case wants is `Ethcoax.Deference Time (sec)`, which both sides register and
   which would measure the cause directly.
2. **The other three ready cases have no reference scenario yet.** The same program route applies:
   `ptp-link-throughput-delay` and `mm1-queue` need their reference-side statistic names confirmed
   first (`Traffic Sink.*` is attested; the link throughput's direction suffix is not), and
   `aloha-bus-collisions` needs a bus of transmit-only stations, which is `nlcoax.em.c` with a
   different node model.
3. Wave 4: routing protocols (OSPF, RIP, BGP, then IS-IS, EIGRP, MPLS, multicast) through the
   route-installation interface the ip module exposes.
4. Wave 5: ATM/Frame Relay/wireless, Qt 6 desktop UI, then SDN (S1 OpenFlow switch model,
   S2 real Ryu/os_ken bridge in real time, S3 ONOS, S4 virtual-time lockstep).
5. Keep the `sim/docs/*.md` specs and `process-kp-coverage.md` in step with the code.
   Each module's own open items are listed at the end of its doc; the wave-3 reviewers left 54
   of them (documented limits, not defects).
