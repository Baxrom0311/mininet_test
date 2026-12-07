# Port: transport, applications, traffic and QoE (slice `transport-apps`)

Code: `lab/opnet/transport_apps/` (`g107.py`, `tcp_config.py`, `tcp_stats.py`, `app_models.py`, `probe.py`, `api.py`).
Hooks in shared files (small, additive): `lab/apps.py` (new types in `MODEL_TYPES`, `expand`, `validate_app`, `postprocess`),
`lab/engines/emulation.py` (per-flow TCP flags, `TcpProbe`), `lab/scenario_validation.py` (`tcp` key), `lab/server.py` (router).
Tests: `lab/tests/test_opnet_transport_apps.py` (26 tests). Source labelling: every value is `measured` (kernel / iperf3),
`derived` (arithmetic on measured values, formula stated) or `analytic` (model, named). Traffic is always real iperf3 TCP/UDP.

## Scenario syntax (new app `type`s)

`voice email database telnet vconf custom profile demand background`, plus `preset` (OPNET preset names), and a `tcp` object on any
app (`{variant, mss, window, rcv_buffer, snd_buffer, sack, window_scaling, timestamps, nagle, init_cwnd, init_rwnd, rto_min_ms, delayed_ack, ecn, ...}`).
`GET /api/opnet/transport-apps/catalog` lists everything; `POST .../tcp/plan`, `.../expand`, `.../voice/evaluate` are dry-run previews.

## Mapping table

| OPNET feature | NetLab implementation | Status | Test |
|---|---|---|---|
| TCP flavours Reno / NewReno | `tcp_config.VARIANTS` -> `iperf3 -C reno` + sysctl `tcp_congestion_control` (Linux reno = NewReno recovery) | done (Reno approx: pass `sack:false` for dup-ACK-only) | `TcpConfig.test_variants` |
| Cubic, BBR, Vegas, Westwood, HTCP, HighSpeed (beyond OPNET) | same path; `modprobe tcp_<cc>` if not loaded; read-back verifies the kernel accepted it | done | `test_apply_readback_and_mismatch` |
| TCP params: MSS, receive buffer, window scaling, SACK, ECN, timestamps, Nagle, initial cwnd (Slow-Start Initial Count), min RTO | iperf3 `-M/-w/-N`, sysctls `tcp_rmem/tcp_wmem/tcp_sack/...`, route attrs `initcwnd/initrwnd/rto_min` via `ip route change` | done (exact), read back from kernel | `test_knobs` |
| Delayed ACK Mechanism | route `quickack 1` for `disabled` | partial: segment/clock modes and Max ACK Delay (200 ms) have no Linux knob | `test_knobs` |
| Fast Retransmit / Fast Recovery on-off | `tcp_reordering` (dupthresh) only | partial: cannot disable in Linux | catalog |
| Initial RTO, Max RTO, RTT gains, Karn, persistence timer | -- | not possible: compiled into the kernel (stated in `PARAM_MAP`, fidelity `fixed`) | `test_catalog_is_honest_about_fixed_knobs` |
| `TCP Connection.*` (cwnd, ssthresh, flight size, SRTT, RTT dev, RTO, remote rcv window, SACKed data, retransmission count, send delay RCV-WND / CWND, traffic) | `tcp_stats.parse_ss` + `to_opnet` from `ss -tinO`, sampled 1 Hz by `TcpProbe` in the emulation run (`result["tcp"]["connections"]`, per-connection series + min/avg/max) | done (measured; Flight Size, SACKed, Send Delay (CWND) are `derived`) | `TcpStats.*`, `Probe` |
| `TCP.*` node stats (active connections, retransmissions, segments/s, aborts, RST sent) | `/proc/net/snmp` `Tcp:` deltas (`node_stats`) | done (measured) | `test_node_stats` |
| `TCP.Delay`, `TCP.Segment Delay`, Send Delay (Nagle), seq/ack-number stats, Blocked Connection Count | -- | not possible from `ss` (one-way delay / seq numbers need pcap; see `UNSUPPORTED`) | catalog |
| UDP | iperf3 `-u` (existing); jitter/loss measured by iperf3 server | done (pre-existing) | existing |
| HTTP, FTP presets | `preset: web_browsing_light/heavy, ftp_light/heavy` on existing `http`/`ftp`; also inside `profile` | done (preset byte counts are NetLab defaults, not extracted from OPNET) | `test_profile_modes` |
| Email | `email`: send (client->server) + receive (server->client) TCP transfers per interval | done | `test_email_database_telnet_vconf` |
| Database | `database`: query + response transfers per interval | done | same |
| Remote Login / Telnet | `telnet`: two low-rate TCP flows sized from command/response bytes per interval | partial: rate-approximated stream, not per-keystroke request/response | same |
| Voice G.711/G.723.1/G.726/G.728/G.729/GSM, Frames per Packet | `voice` + `g107.packetization` (RTP-sized UDP both ways, EF DSCP default) | done (constant bit rate; no talk-spurt/silence suppression) | `test_voice`, `G107.test_packetization` |
| Voice MOS | `g107.evaluate`: ITU-T G.107 R-factor/MOS from MEASURED delay/jitter/loss; output tagged `source: analytic`; de-jitter buffer = 2 x jitter is an assumption | done (analytic). Ie/Bpl for G.711, G.729A from G.113; G.723.1/GSM/G.726/G.728 flagged `approx` | `G107.*`, `test_voice_mos_is_analytic_from_measured` |
| Video Conferencing | `vconf`: constant-fps UDP both ways; reports measured loss/delay/jitter ("Packet Delay Variation") | partial: no MOS/PSNR model for conferencing | `test_email_database_telnet_vconf` |
| Video streaming | existing `video` type (ABR + P.1203-style QoE, pre-existing) | unchanged | existing |
| Custom Application / Task Config / phases | `custom`: `tasks:[{phases:[{direction, bytes, delay}]}]`, optional repeat | partial: phases scheduled open-loop at nominal offsets (OPNET waits for the previous phase to complete) | `test_custom_phases` |
| Profile Config (Operation Mode Simultaneous / Serial Ordered / Serial Random, start offset, duration, repetition) | `profile` with `applications`, `mode`, `repetition`, `seed` | done (serial-random order is seeded, reproducible; randomness only places workload, never results) | `test_profile_modes` |
| Application deployment (supported profiles / destination preference) | a profile app names its client (`src`) and server (`dst`) | partial: no wizard / many-to-many preference lists in UI; use `matrix_apps` or several profile apps | -- |
| Interarrival PDFs | `constant` (default), `exponential` (seeded) | partial: other PDFs not implemented | -- |
| Demand / traffic flows, time-profile table, traffic scaling | `demand` (`rate`, `table:[{t,bps}]`, `scale`, `transport`, `dscp`) | done (real iperf3 load) | `test_demand_matrix_and_background` |
| Traffic matrix (full/partial mesh) | `app_models.matrix_apps({src:{dst:bps}})` | done (helper; no UI) | same |
| Background traffic | `background` = demand flagged as load; REAL traffic that consumes queues/links | done but different semantics: OPNET's is analytic (adds delay without packets); ours is real | same |
| QoE / SLA per application | `sla:{max_response_s, max_delay_ms, max_loss_pct, max_jitter_ms, min_mos, min_throughput_bps}` -> `summary.sla` (met / violations) evaluated on measured values | done | `test_response_times_and_sla_violation` |
| Response-time statistics (HTTP page, DB transaction, Email, custom) | per-transfer `response_s` from real iperf3 completion (`done_t`) -> `avg/max_response_s`, `per_application` | done on Mininet engine; on analytic/ns-3 the numbers are engine output, tagged `source: engine:<name>` | `PostProcess.*` |

## Honest limits

* The `ss` parser was validated against fixtures in iproute2's one-line format; no live Mininet run was possible here (server SSH needs a
  password not available to this agent). First real run is integration testing: check `result["tcp"]["errors"]`.
* Existing `lab/telemetry/opnet_workloads.py::VoIPMOSCalculator` uses a 100 ms delay knee while `lab/apps.py::mos_from` and the new
  `g107.py` use G.107's Idd formula; the new module is the reference. Left untouched to avoid changing existing reports.
* `tcp` sysctls apply inside each host's network namespace (Mininet hosts); they vanish with the namespace, so there is no restore step in the engine.
* UI forms for the new types are not part of this slice (REST catalog + scenario JSON only).
