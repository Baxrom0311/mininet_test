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

**Superseded by the 2026-12-10 section below: one case IS now validated against the reference
simulator.** Kept because it records the search that justified building a scenario at all. What it
said: nothing was validated, the reason was no longer the VM, and that reason was
that none of the **398** shipped example scenarios can be reproduced with today's modules
(measured 2026-12-10: none uses `ethcoax_station` or `bursty_source`; the one that uses the coax
station models drives them from the application/profile framework; the eight with raw generators
sit on hubs and switches, not a coax bus), and no scenario of ours exists on its side. That is
issue E-V1 in `sim/docs/ethernet.md`, and it is now the **only** one of the three: E-V2 ("only
global statistics can be captured") and E-V3 ("`-probe` aborts the run") were measured wrong on
2026-12-10 and are withdrawn - `-probe` takes a result-set *name*, not a path, and it reaches local
statistics. (Their name was read as `<network>.<node>.<group>.<statistic>` here; that is the
composition only when the probe names no module, as the shipped probe files do. With a module
named it is `<subnet>.<node>.<module>.<group>.<statistic>` - see the 2026-12-10 section below.)

Captured oracles live outside the repository in `~/netlab-oracles/opnet/`
(`first-capture/`, `coax-lan-10seeds/` with its ten staging files and the reference file built from
them). Nothing of the reference simulator is in the repo.

## Status (2026-12-10, branch `sim/ema-reference`)

**The project has its first real comparison against the reference simulator, and it passes.**
`eth-coax-bus-csmacd` now has an `opnet.ref` built from ten runs of a scenario that exists on the
reference side, and all four of its statistics agree:

| statistic | reference | ours | difference |
|---|---|---|---|
| `Ethcoax.Delay (sec)` mean | 0.00012105000000066155 s | 0.00012104999999996998 s | 6.9e-16 s (-5.7e-12 relative), band 3e-14 |
| `s0.mac Ethcoax.Load (bits/sec)` sum/time | 100000 | 100000 | bit-identical |
| `s1.mac Ethcoax.Traffic Received (bits/sec)` sum/time | 100000 | 100000 | bit-identical |
| `s0.mac Ethcoax.Transmission Attempts` mean | 1 | 1 | bit-identical |

Both sides are deterministic at this operating point (all ten runs of each give the same number to
the last bit), so the verdict is the exact check `|d| <= Delta`, not a t-test. The one non-zero
difference is **per-sample** arithmetic, not accumulation: both sides form the delay as the
difference of two absolute times held as doubles, so each sample lands on the double grid at its
own instant (up to `ulp(t)`, 1.4e-14 s near t = 100 s) and the window mean is the weighted average
of those grid values. The band is sized from that - 3e-14 s = `2 * ulp(duration_s)` - and the two
means bracket the exact closed form. Re-derived from the staged series on 2026-12-10; the first
write-up called it accumulation over 36000 additions, which is fourteen times too small and the
wrong sign (`sim/docs/validation.md` section 6).
`netlab-validate run eth-coax-bus-csmacd`: 4 pass, 0 fail, 0 inconclusive.

### The one real disagreement it found (issue E-V5, `sim/docs/ethernet.md`)

No compared number disagrees, but the raw series does. The reference writes the falling edge of
`Ethcoax.Load (bits/sec)` at the **end of the frame's transmission** - 120.8 us after the rising
edge, at the same instant as that frame's `Transmission Attempts` - so its `Load` is a level held
for as long as the frame occupies the medium. `EthernetMac::write_load_stats` writes the value and
the 0 back to back, so ours is an impulse, and `spec-ethernet-arp.md` section 5.3 specifies it that
way, so the spec is wrong too. `sum`, `count`, `mean` and `sum-per-time` are identical either way -
which is why the case passes honestly - but a `time-average` is 12.08 bits/s on their side and 0 on
ours, and `time average` is the default capture mode of the shipped probe files. Quantified, left
unfixed, smallest reproduction written down (one station, one frame). `Traffic Received` is an
impulse on both sides and `Transmission Attempts` is written at the same instant on both, so this
is specific to `Load`.

The general lesson for every case after this one: four numbers agreeing over a window is not the
same claim as four signals agreeing. A statistic's shape has to be checked on the series, which the
probe route now makes possible.

### The second finding: the window edge, and how much of it rounding really covers

Our case design, not either model. `s0`'s frame at the window start is printed by the reference's
converter as `9.999999999999831` - 0.169 ps below the window start of 10 s, because its times
carry its own clock's drift. At face value that row is outside the half-open window and
`sum-per-time` would read 99988.9 against our 100000, which is 1.1e-4 against a 1e-7 band: a
failure. It reads 100000 because `SimTime::from_seconds` is `llround(s * 1e12)`, so an instant is
included whenever it is no more than **0.5 ps below** the edge - a factor-three margin here, and
0.17 ps the other way would have been inside too. (The first write-up said a +0.17 ps drift would
have failed the case. Wrong in both direction and magnitude.)

What rounding does not do is make the arrangement safe. Measured over all 9990 of `s0`'s write
instants in the staged seed-1 series: the drift envelope is **-4.164 ps to +14.248 ps**, and
**2558 of 9990 (25.6 %)** are printed more than 0.5 ps early. A warm-up of 50, 60 or 70 s would
each have dropped its edge sample and read ~99980 against 100000.

Rule for every case after this one: **a window edge must never coincide with a source write
instant** - so the warm-up must not be an exact multiple of the source interval, and for a case
whose numbers are sums or counts the duration must be offset by the same amount so the window
length stays a whole number of intervals (10.005 / 100.005 for a 10 ms source). It is step 4 of
"adding a case" in `sim/docs/validation.md`. This case is not re-windowed - that would mean
re-running the reference side - but the reliance is no longer incidental: `Window::edge_tolerance`
is explicit, `build_reference` sets it to 1 ns for reference series (70x the measured envelope),
it is recorded in `opnet.ref` as `meta edge-tolerance`, and re-deriving the file with it in place
reproduces every number unchanged.

### What unblocked it: the scenario is a PROGRAM

The blocker was never the VM and in the end it was not the GUI either. The installation ships
`op_mkema`, the compiler of its External Model Access (EMA) API, and a C compiler is installed, so
the scenario is written in C and compiled. Three programs, all **outside** this repository in
`~/netlab-oracles/opnet/ema/` with a README:

* `nlgen.em.c` - reads any model (network / node / process / probe list) and emits an EMA program
  that recreates it. This is the learning tool: every attribute name, type code and value form
  used below was read out of generated code instead of guessed.
* `nlfix.em.c` - writes repaired copies of two installed models into the model directory.
* `nlcoax.em.c` - builds `NETLAB-ethcoax4.nt.m` (the network) and `NETLAB-ethcoax4.pb.m` (the probe
  list), parameterised by station count, bus geometry, interarrival and packet size.

The recipe in our own words is `sim/docs/validation.md` section 13. The six facts that cost the
most time:

1. the API's initialisation call parses the `argc`/`argv` it is given as *preferences*; an EMA
   program with its own command line must initialise with an empty preference list and read
   `argv` itself.
2. a network model's model-level attributes (the one naming the view subnet among them) are
   **required** at write time - without them the write fails, naming the one it is missing.
3. the generator's `Packet Size` is in **BYTES**, not bits as the station model's own documentation
   says: `constant (1000)` gives an 8208-bit frame, `constant (125)` the 1208-bit one we wanted.
   `nlcoax.em.c` therefore takes its payload argument in **bits** - the case's own `payload_bits`,
   passed verbatim on both sides - and divides by 8 itself, refusing a payload that is not a whole
   number of bytes.
4. a probe's `capture mode` takes `"normal"`, which records **every sample**. The 101-point bucket
   grid of the earlier session was the shipped probe file's own `bucket/.../time average`, not a
   property of the probe route - so local statistics are fully comparable and the caveat that hung
   over three of the four statistics is gone.
5. a local statistic is named `<subnet>.<node>.<module>.<group>.<statistic>` - the module is in it
   when the probe names one.
6. `-vector_patterns` takes exactly **one** pattern per invocation. A comma-separated value exports
   nothing at all, silently. `fetch_reference.sh` now runs one conversion per pattern and
   concatenates the bodies, which is byte for byte the layout of a multi-statistic export.

### A defect on the reference side (issue E-V4, `sim/docs/ethernet.md`)

The installed `sink` process model is damaged: two stray states and a second *unconditional*
transition out of `DISCARD`, so every node containing a `sink` module aborts the run,
reporting more than one true transition out of that state. `std/base/sink.pr.m` is the only process model in
the library whose header names this machine and revision 2 instead of the vendor's build host and
revision 1, and no shipped scenario uses a node model containing a `sink`, which is why nothing had
hit it before. `nlfix.em.c` writes repaired **copies** (`nl_sink`, and `nl_ethcoax_station` =
`ethcoax_station_adv` pointed at it) and never writes to the installation. The sink registers
nothing the case compares, so it cannot move a compared number - but a future case that compares
`Traffic Sink.*` on a coax station would depend on the repair being faithful.

### Where the artefacts are

* in the repo: `sim/validation/reference/eth-coax-bus-csmacd/opnet.ref` (numbers + provenance),
  the case definition, the tooling fix, the docs and a test that pins the captured file to the
  case's own seed list and to the closed form.
* outside the repo: `~/netlab-oracles/opnet/ema/` - the EMA programs, the manual text we read, the
  EMA code generated from installed models, `refroot/.../staging/` (the converter's own output, ten
  files) and the verdict as printed.

## Next steps
1. **The loaded coax operating point.** It is the case the reference simulator is actually needed
   for - backoff, jam, the collision counter and the deference timer have still never been
   compared - and it costs one command on each side now: `nlcoax.em.x` takes the interarrival as
   an argument, and lowering `interval_s` towards `stations * frame_time` (about 0.5 ms for these
   parameters) reaches contention. Write it as a second case rather than changing this one, since
   this one's exactness is what makes it a regression gate.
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
