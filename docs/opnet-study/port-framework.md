# Port: OPNET modelling framework -> NetLab (slice `framework`, branch `opnet/framework`)

Backlog items refer to `04-gap-analysis-vs-netlab.md` section 2. All tests are in
`lab/tests/test_opnet_framework.py` (42 tests). Nothing here was run against a live Mininet/FRR host:
the `ip monitor` path is unit-tested with fakes and a captured-format sample only.

## Statistic registry API (for the other slices)

Module `lab/opnet/stats.py`. Register your statistics at import time of your module:

```python
from lab.opnet.stats import register, get, all_stats, by_prom_name, by_result_key

register("OSPF", "Hello Packets Sent", "packets", "node",
         source="measured",                      # "measured" | "analytic" | "simulated"
         prom_name="netlab_ospf_hello_tx_total", # optional, must be unique
         result_key="nodes.ospf_hello_tx",       # optional "<section>.<field>" in run results, unique
         description="...")                      # -> frozen Stat, id "OSPF.Hello Packets Sent"
```

* `scope`: `global | network | node | interface | link | flow`. `id` = `<group>.<name>`; label = `id (unit)`.
* Same id + identical fields = no-op; same id with different fields, or a duplicate `prom_name`/`result_key`, raises `ValueError`.
* Built-ins live in `lab/opnet/builtin_stats.py` (lazy-loaded on first `get/all_stats`). Existing Prometheus names are unchanged.
* A registered `result_key` of the form `flows.<f>`, `links.<f>`, `nodes.<f>` (point field `<f>` in `flows[*].series`, `links[*]`, `nodes[*]`) is automatically picked up by `summary.csv`, `vectors.csv` and probes. `convergence.<f>` appears in `summary.csv` only.
* `test_every_prometheus_metric_is_registered` fails if a `register_metric("netlab_...")` in `telemetry/prometheus_exporter.py` has no registry entry: add yours to the registry when you add a metric.
* HTTP: `GET /api/telemetry/statistics`.

Other framework entry points: `lab/opnet/framework/collect.py` (`collect`, `summarize`), `routemon.py`, `schedules.py`, `probes.py`,
`diff.py`, `lint.py`, `trace.py`, `seeds.py` (`entity_rng`), `environment.py`, `views.py`, `api.py` (routes), `run_hooks.py` (`finalize_run`, called once in `engines/manager.py`).

## Mapping table

| OPNET feature | NetLab implementation | Status | Test |
|---|---|---|---|
| Convergence Duration with end rule (item 1) | `engines/nodestats.py::convergence(quiet_s)`; `converged_s` = last route change - trigger; `settled` only if quiet for `quiet_s` (scenario field `convergence_quiet_s`, default 1.0 = one sample step) | done. OPNET's exact end rule is UNVERIFIED, this is a documented stand-in | `ConvergenceRuleTests` |
| Convergence Activity, first-change (detection) time (item 1) | fields `activity`, `route_changes`, `first_change_s`, `first_burst_s`, `late_changes` | done | same |
| Router vs network split (item 1) | `per_router{dev:{first_change_s,converged_s,activity}}` + `convergence_routers.csv`; `convergence.csv` gets columns appended at the END | done | `ExportTests` |
| Detection vs reconvergence split by failure mode (item 8) | only `first_change_s` (trigger to first table change). `mode: carrier\|silent` NOT implemented | partial / deferred | - |
| Sub-second route-change timestamps (item 2) | `opnet/framework/routemon.py`: `ip -4 monitor route` per router namespace via `mnexec`; each notification triggers a `/proc/<pid>/net/route` re-read stamped with wall clock; polling remains as fallback; `route_monitor:{mode,triggers}` in the result | done in code, NOT verified end-to-end on a lab host. Error bound (notification latency + one /proc read) not measured | `RouteMonitorTests` (parser sample, fakes, fallback) |
| Statistic vocabulary `<Group>.<Name> (unit)`, scopes (item 3) | `opnet/stats.py`, `builtin_stats.py`, `GET /api/telemetry/statistics`; every exporter metric registered | done | `RegistryTests` |
| Collection modes all-values / sample / bucket(sum,avg,min,max,count) (item 3, 10) | `framework/collect.py` | done (sample = zero-order hold at k*every or every n-th; bucket stamped at bucket end) | `CollectTests` |
| Scalar + vector export, `op_cvov`-like (item 4) | `summary.csv` (n,min,max,first,last,mean,std[n-1], unit, source), `vectors.csv`, registry names; wired in `report_export.py` | done; no TSV/Parquet | `ExportTests` |
| Result schema version + env capture (item 5) | `result_schema: 2` in results (`run_hooks.finalize_run`); `reproducibility` runtime gets `environment` (mininet, ovs, frr, kernel; None when missing); not in `comparison_key` | partial: docker image digests not captured | `test_environment_capture_never_raises`, `test_seed_record_and_finalize` |
| Network Difference Report (item 6) | `framework/diff.py` (`design_diff` reuse + added/removed/changed devices/links + unified diff of FRR startup text; x/y ignored by default), `POST /api/opnet/diff` | done (API). No CLI subcommand, nothing painted on the canvas | `DiffTests`, `ApiTests` |
| Config lint 0-100 (item 7) | `framework/lint.py`, `POST /api/opnet/lint`: bad/duplicate IP, overlapping subnets, OSPF timer mismatch (explicit or one-sided), dead < 3 x hello, missing router-id, non-zero areas without area 0, MTU mismatch (when `interfaces.*.mtu` set), router-router link without daemon/route/gateway, unreachable flow endpoints. Score = 100 - 15/error - 5/warning - 1/info | done; rules are conservative, all bundled examples have 0 errors | `LintTests` |
| Failure objects fail/recover at t, reusable named schedules (item 9) | `framework/schedules.py`; project `failure_schedules`, scenario `failure_schedule` or `failures:{"ref":..}`; hooked into `failures.py` (`validate/expand/link_down_map/postprocess`) | done in backend. No UI (`ScenarioFailures.tsx` untouched). Overlapping windows of different objects on one link are not merged | `ScheduleTests` |
| Probes (item 10) | `framework/probes.py`, scenario `probes:[{stat,object,start_s,stop_s,mode,...}]`, validated in `scenario_validation.py`, applied in `finalize_run`. Default (no probes) = unchanged | done in backend; no UI. Scalars (convergence, availability, flow `summary`) are not probe-able | `ProbeTests` |
| Scenario Manager matrix (item 11) | `framework/views.py::scenario_matrix/duplicate_scenario`, `POST /api/opnet/matrix`, `/matrix/duplicate`; "run all" = existing `POST /api/runs` per row | partial: API only, no React screen/browser test | `ViewTests`, `ApiTests` |
| Reproducibility: seeds, per-entity RNG (items 5, 14) | `framework/seeds.py` (`entity_rng`, `seed_record`) stored as `seeds` in each result; says what is and is not seeded | partial: failure injector already per-target (tested: adding a link changes nothing for `l4`); chaos/traffic not migrated | `TraceSeedEnvTests` |
| Event trace + first divergence (item 15) | `framework/trace.py`, `trace_sha256` in results, `POST /api/opnet/trace/diff` | done; use `tol_t` for emulation (not bit-deterministic) | `test_first_divergence` |
| Effective configuration view | `views.effective_config`, `POST /api/opnet/effective-config` (user vs expanded scenario, defaults applied, JSON-pointer diff, seeds) | done (API) | `ViewTests` |
| Fake-formula convergence (`engines/convergence_engine.py`) | grep: only its own test imports it. Marked DEPRECATED, emits `DeprecationWarning`, output carries `source: heuristic-estimate` | done (kept, not removed, because its test exists) | `DeprecationTests` |
| SPF throttle presets, OSPF neighbor timeline (items 12, 13) | not started (other slices) | deferred | - |

## Honesty notes

* `analytic`/`simulated` convergence is labelled with `source` in each convergence record; emulation is `measured`.
* The quiet-period rule is a modelling choice, not a verified copy of OPNET's. `converged_s` keeps its old meaning (last change in the window) so existing smoke tests and UIs are unaffected; `settled=false` marks values that are lower bounds.
* Full-suite result in the worktree on macOS (no Mininet): 2248 passed, 30 skipped, 16 failed. The same 16 fail on untouched `origin/main` here (adaptive workers, installers, scale benchmark, studio transport, telemetry lifecycle, project save).
