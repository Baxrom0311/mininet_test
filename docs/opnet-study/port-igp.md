# Port: interior routing protocols (slice `igp`)

Code: `lab/opnet/igp/` (profiles, ospf_cfg, isis_cfg, rip_cfg, eigrp_cfg, igrp, stats, hooks, validate, api).
Tests: `lab/tests/test_opnet_igp.py` (text/parsing level; no root, no FRR needed).
Syntax is plain FRR vtysh that is identical on 8.x and 10.x (no `ip pim rp`-style version splits).
Existing generators (`lab/ospf.py`, `lab/isis.py`, `rip_frr_config` in the Mininet driver) are
extended, not duplicated: each appends the output of the matching `*_cfg` module. Validation is
wired into `model.validate_project` (additive) and the REST router `/api/opnet/igp/{profiles,support,validate,preview}`.

Verification status: nothing in this slice was run against a live FRR (server not reachable from this
session). vtysh JSON/text parsers are tested against fixtures written from FRR's documented output;
field names may need adjusting on first real run (`ospf_interface_timers` is tolerant of missing keys).

| OPNET feature | NetLab implementation | Status | Test |
|---|---|---|---|
| OSPF hello / dead / retransmit / transmit delay / priority / cost (interface) | `ospf_cfg._render_interface` (+ base `lab/ospf.py`) | done | `test_ospf_profile_overrides_p2p_fast_defaults`, `test_ospf_auth_and_interface_attrs` |
| OSPF passive interface | base `lab/ospf.py` | done (pre-existing) | `test_frr_config_generators.py` |
| OSPF areas, stub / totally-stub / NSSA / totally-NSSA, default-cost, ABR range (cost / not-advertise) | `ospf_cfg._render_areas` | done | `test_ospf_areas_stub_nssa_vlink_range` |
| OSPF virtual links | `area N virtual-link RID` | done (config); adjacency not live-tested | same |
| OSPF authentication (null / simple / MD5) | `ospf_cfg._render_interface` | done | `test_ospf_auth_and_interface_attrs` |
| OSPF LSA types 1-5/7 | produced natively by ospfd for the configured area types; no per-type config exists in OPNET either | done by FRR (not configurable) | - |
| OSPF SPF calc "LSA Driven" Delay 5 / Hold 10 | `timers throttle spf` (profile `opnet-default`: 5000/10000/10000 ms) | partial: throttle semantics differ slightly from OPNET hold logic | `test_ospf_profile_*` |
| OSPF SPF "Periodic" style, MIN_LS_INTERVAL 5 s | none in FRR | not-possible | - |
| OSPF LS refresh / min arrival / auto-cost ref bw / default-information / abr-type / rfc1583 | `_render_router` | done | `test_ospf_default_information_and_misc` |
| OSPFv3 | `ospf6d` daemon exists in the model, no new attribute coverage | not done (out of this slice's depth) | - |
| IS-IS levels, metric style, metrics, passive, hello, LSP-gen, SPF interval | base `lab/isis.py` | done (pre-existing) | `real_isis.py` |
| IS-IS DIS priority, circuit type, CSNP/PSNP, LSP refresh / max lifetime / MTU, overload bit | `isis_cfg` | done | `test_isis_*` |
| RIP v1/v2, timers, passive, networks, redistribute | base `rip_frr_config` | done (pre-existing) | `test_frr_config_generators.py` |
| RIP version / split horizon (simple, poisoned reverse, off) / per-interface send/receive version / default-information / default-metric / distance | `rip_cfg.rip_extra_config` | done | `test_rip_extras` |
| RIPng | `rip_cfg.ripng_config` (needs `ripngd`, now in `FRR_DAEMONS` and the daemons file) | partial: text-tested only | `test_ripng_block` |
| EIGRP AS, K-values, variance, max paths, hello / hold, bandwidth / delay, summary addresses, passive, redistribute | `eigrp_cfg.frr_config` via FRR `eigrpd` (daemons file now enables it; driver applies the config) | partial: FRR eigrpd is IPv4 classic mode only, no named mode / stub / offset-list; not run live | `test_eigrp_config`, `test_eigrp_validation` |
| IGRP | `igrp.py`: **not possible on FRR** (no daemon). Labelled alternatives: `igrp_metric` (`source: analytic`) and `emulate_with_eigrp` (`source: emulated-by-eigrp`; metric = 256 x IGRP composite) | not-possible (alternatives provided) | `test_igrp_not_possible_and_labelled` |
| Timer presets with OPNET defaults | `profiles.py`: `opnet-default`, `frr-default`, `lab-fast` for ospf / isis / rip / ripng / eigrp (+ igrp). OSPF and EIGRP values verified against the study docs; RIP (garbage 60 = flush 240 - timeout 180), IS-IS and IGRP defaults are flagged `verified: false` | done / partially verified | `test_profiles_*` |
| `OSPF.Traffic Sent/Received`, `OSPF.Total OSPF Protocol Traffic Sent`, `OSPF Advanced.<type> Traffic Sent` (Hello, DD, LSR, LSU/LSAck multicast + unicast) | `stats.summarize` + `opnet_statistics` from a real tcpdump pcap (`stats.capture`, `tcpdump_cmd`); `source: measured` | done; "Retransmission Traffic Sent" not derivable from packets, omitted | `test_ospf_stats_from_pcap` |
| `RIP.*`, `RIPng.*`, `EIGRP.*`, `ISIS.*` traffic stats by packet type | same pipeline (RIP command, EIGRP opcode incl. ACK, IS-IS PDU type) | done; names other than OSPF / `RIP.Traffic Sent (packets/sec)` follow the OPNET pattern but are unverified (`opnet_name_verified: false`) | `test_eigrp_rip_isis_classification` |
| Rates need a window | counters always returned; `bits/sec`, `packets/sec` only when the capture window > 0 (no invented rates) | done | `test_no_rate_when_window_zero` |
| Applied-config check (configured vs FRR-reported attributes) | `stats.ospf_interface_timers` + `verify_applied`, neighbor/timer parsers for OSPF, IS-IS, RIP, EIGRP | done on fixtures | `test_vtysh_parsers` |
| `*.Router/Network Convergence Duration/Activity` | NOT implemented here (owned by another slice). Hooks: `hooks.PROBES` (vtysh commands per protocol), `ROUTE_MONITOR_CMD`, `subscribe/emit` (`config_applied`, `neighbor_state`, `spf_run`, `stats_sample`), `hooks.snapshot` | hooks only | `test_hooks_snapshot_and_isolation` |

## Config schema summary

`dev.config.ospf`: `profile`, `areas{}`, `spf_throttle`, `lsa_min_arrival_ms`, `refresh_timer`,
`auto_cost_reference_bandwidth`, `default_metric`, `abr_type`, `rfc1583_compat`, `default_information`,
`interfaces{IF: hello_interval, dead_interval, retransmit_interval, transmit_delay, priority, mtu_ignore, authentication, auth_key, md5_keys}`.
The older descriptive form `areas: {"0.0.0.0": [prefixes]}` (used by `lab/geo`) is ignored.
`dev.config.isis` / `rip` / `ripng` / `eigrp`: see the module docstrings. `dev.config.igrp` is rejected by validation with a pointer to the EIGRP emulation.

## Known gaps

- No live-FRR run in this slice; JSON field names in vtysh parsers unverified on 8.x/10.5.
- OPNET stat names for non-OSPF protocols are patterned, not confirmed.
- Hello jitter (+0..10 %), OSPF MANET and per-LSA-type flooding pacing have no FRR equivalent.
- OSPF "SPF Periodic" style and MIN_LS_INTERVAL not expressible.
