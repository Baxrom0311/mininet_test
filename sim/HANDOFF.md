# NetLab sim — session handoff (2026-12-09)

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

## Status (2026-12-09, after wave 3)
Waves 1-3 are merged into `sim/foundation`: 17 modules - core, kernel, rng, results, model,
packet, netaddr, netmodel, process (waves 1-2) and ethernet, arp, ip, udp, tcp, apps, cli,
validate (wave 3). ~240k lines, 1099 test cases, 19 ctest suites.
Every module went through one builder, three independent adversarial reviewers (correctness,
determinism/performance, OPNET fidelity and clean-room) and a fixer. Wave 3 alone: 40 agents,
186 reviewer findings, 176 fixed.
All 19 suites pass under GCC 15 + ASan/UBSan, Clang 21 + ASan/UBSan and GCC + TSAN.

Merge notes (semantic conflicts resolved by hand, see `pre-wave3` tag for the base):
- `sim/.gitattributes` keeps `*.csv` and `*.ref` under `sim/` out of git-lfs; the root
  `.gitattributes` made the cli module's golden CSV a pointer file and the suite compared
  against it.
- Two branches fixed the same shared-/tmp flake in `kernel/tests/test_trace.cpp` and the same
  load-sensitive budget in `model/tests/test_scale.cpp`; the better of each was kept.
- The two spec files edited by two branches each (`spec-ethernet-arp.md`, `spec-udp-apps.md`)
  keep both appendices, the ARP items renumbered to 56-61.

The real OPNET VM is reachable again: the in-VM poller had been dead since 2026-12-08 13:59
(46 queued requests). It is restarted and now installed in the VM's Startup folder
(`%APPDATA%\...\Startup\netlab_poller.bat`), so it survives a reboot. `~/bin/winkeys` types
into the VM through the QEMU monitor (`docker exec opnet_win`, `/run/shm/monitor.sock`) when
the console has to be driven without a VNC client. `sim/tools/opnet/probe_vm.sh` answers
"vm ok, simulator found in C:\Program Files\OPNET\14.5.A\sys\pc_intel_win32\bin".

## The reference simulator in practice (2026-12-09)
- The VM answers again and `sim/tools/opnet/probe_vm.sh` passes. The in-VM poller is hardened
  (each job runs in its own `cmd /c`, so a job that aborts can no longer kill the loop) and is
  installed in the Startup folder; `~/bin/winkeys '<text>' --run --enter` drives the console
  through the QEMU monitor when the poller itself has to be restarted. The Windows firewall is
  off in the VM, because its "allow access" dialog is modal and silently blocks the poller.
- ~~There is no C compiler in the VM~~ **Visual C++ 2005 (VC8) and the Windows SDK are installed
  now** (2026-12-09), the simulator builds its object repository and real runs work. A 300 s run of
  a shipped LAN scenario is 320k events in 0.06 s of wall clock. What the batch tools actually do,
  measured rather than read out of their help, is section 12 of `sim/docs/validation.md`; the four
  facts that cost the most time are: a run records nothing without `-record_gstats TRUE`;
  `-record_gstats TRUE` records **global statistics only**; `-ov_file` is a result-set *name*
  resolved against `mod_dirs`, not a path (with a path the run silently writes no container);
  and both `-probe <file>` and `op_cvov -vector_data` without `-vector_patterns` abort with
  "Invalid Memory Access".
- `%USERPROFILE%\op_admin\env_db14.5` holds the preferences; `mod_dirs` is
  `C:\Users\Docker\op_models`, so a scenario has to be copied there to be runnable.
- **OPNET ships ready-made example scenarios** in
  `C:\Program Files\OPNET\14.5.A\models\std\example_networks\` as `<project>-<scenario>.nt.m`
  (plus `.pb.m` probe files), which is exactly the `-net_name` form: RIP, OSPF, BGP, EIGRP,
  ISIS, MPLS, IP_Multicast, IP_QoS, IP, LANs, Routing, ATM, Frame_Relay and ~40 more. These are
  the natural validation cases for waves 4 and 5: run the scenario in the VM, build the same
  topology in netlab, compare aggregates. Their topology must be read out of the VM (the local
  read-only extract `~/opnet_std/std/example_networks` holds only two files).

## Status (2026-12-09, branch `sim/first-validation`)
The reference simulator has now been **run**, ten seeds of one of its own scenarios have been
captured through our own harness end to end, and the export parsers are checked against real
output instead of against help text. What came out of it:

- the capture tooling is fixed against measured behaviour (`sim/tools/opnet/`), both export body
  parsers are label-driven and strict, and the fixtures are excerpts of real exports
  (`sim/docs/validation.md` sections 5 and 12);
- two new commands make the next case cheap: `netlab-validate inspect-export <staging file>`
  (what the reference recorded) and `netlab-validate run-stats <case>` (what ours records, with
  every reduction). `parse-export --map` folds staging files into a reference file before a case
  exists for them;
- one new ready case, `eth-coax-bus-csmacd` - four stations on a 10Base2 coax segment through
  `EthBuilder`, collision-free by construction, four exact numbers, passing against theory. The
  suite's `--require-pass` is 12;
- a defect in our own harness, found by that case: `summarize()` reported a non-zero standard
  deviation for bit-identical values (the mean of n identical x is fl(n*x)/n, one ULP off x
  whenever n*x is not exactly representable), which silently moved a deterministic quantity off
  the exact branch of the verdict rule onto a meaningless t-test. Fixed.

**Still nothing is validated against the reference simulator**, and the reason is no longer the VM.
It is that none of the **398** shipped example scenarios can be reproduced with today's modules
(measured 2026-12-10: none uses `ethcoax_station` or `bursty_source`; the one that uses the coax
station models drives them from the application/profile framework; the eight with raw generators
sit on hubs and switches, not a coax bus), and no scenario of ours exists on its side. That is
issue E-V1 in `sim/docs/ethernet.md`, and it is now the **only** one of the three: E-V2 ("only
global statistics can be captured") and E-V3 ("`-probe` aborts the run") were measured wrong on
2026-12-10 and are withdrawn - `-probe` takes a result-set *name*, not a path, and it reaches local
statistics under `<network>.<node>.<group>.<statistic>`.

Captured oracles live outside the repository in `~/netlab-oracles/opnet/`
(`first-capture/`, `coax-lan-10seeds/` with its ten staging files and the reference file built from
them). Nothing of the reference simulator is in the repo.

## Next steps
1. **Build the comparable scenario on the reference side.** The recipe is in
   `eth-coax-bus-csmacd`'s `opnet_note`: one `Eth_Coax` bus, four `ethcoax_station` nodes at equal
   spacing, the bus delay set so adjacent taps are 250 ns apart, a constant 0.01 s interarrival of
   constant 1000-bit packets with the start times staggered by 2.5 ms, each destination range
   pinned to the neighbour. A few Rapid Configuration steps in the GUI (`~/bin/winkeys` types into
   the console, `~/bin/vmstep` photographs it). Then `netlab-validate capture-reference
   eth-coax-bus-csmacd` writes the first real `opnet.ref` and the first real verdict. Everything
   else for that is already in place and tested.
2. **Measure the probe's capture mode.** The probe route works and reaches every local statistic
   (E-V3 withdrawn), but the one probe-collected vector read end to end came back as a bucket grid
   (one value every 3 s, empty buckets printed `Undefined`) rather than the raw sample series.
   Whether a probe can be set to record every sample decides whether a local statistic can be
   reduced with the same arithmetic as ours. That is the next reference-side question.
3. Wave 4: routing protocols (OSPF, RIP, BGP, then IS-IS, EIGRP, MPLS, multicast) through the
   route-installation interface the ip module exposes.
4. Wave 5: ATM/Frame Relay/wireless, Qt 6 desktop UI, then SDN (S1 OpenFlow switch model,
   S2 real Ryu/os_ken bridge in real time, S3 ONOS, S4 virtual-time lockstep).
5. Keep the `sim/docs/*.md` specs and `process-kp-coverage.md` in step with the code.
   Each module's own open items are listed at the end of its doc; the wave-3 reviewers left 54
   of them (documented limits, not defects).
