# Port: OPNET workflow concepts in the React UI (slice `ui`)

Branch `opnet/ui`. Source: `docs/opnet-study/03-network-models-scenarios-statistics.md` sec. 3 (GUI, scenarios, attributes),
4.1 (Application/Profile/Task config), 5 (statistics, collection modes), screenshots in `docs/opnet-study/img/`.

New UI entry: top bar tab **OPNET Workbench** (`lab/ui/src/features/OpnetWorkbench.tsx`, sub-panels in `features/opnet/`,
pure logic in `lib/opnet/`). Built output `lab/web-react/` is tracked, so it was rebuilt and committed.

## Feature table

| OPNET feature | NetLab implementation | Status | Test |
|---|---|---|---|
| Project / scenario tree (Project Editor title: Project > Scenario) | `ScenariosPanel.tsx` (tree + counts of completed runs, link to the existing scenario editor) | done | `opnet.browser.mjs` step 1 |
| Scenarios > Duplicate Scenario (copies everything except results) | `lib/opnet/model.ts: duplicateScenario` (deep copy of the scenario plus its probe list) | done | `opnet.test.mjs` "scenario duplicate", browser step 2 |
| Manage Scenarios table (#, name, duration, results; rename in place, collect results, new, delete) | `ScenariosPanel.tsx`: editable name/duration, per-row run, "Collect results (n)", "Collect all" via the existing `POST /api/runs` | partial: edits apply immediately (undo with Ctrl+Z) instead of OPNET's "apply on OK"; no discard-results, no row reordering; run history shows the 50 newest runs | browser step 3 |
| Network / Object-Attribute Difference Report | `diffScenarios` (JSON-pointer diff, apps matched by id) shown for exactly two ticked scenarios. Optional contract endpoint `POST /api/opnet/v1/projects/{p}/scenarios/diff` is not called yet (client-side diff is complete) | partial: scenario definitions only (topology is shared by all scenarios in NetLab); no "Live differences" painting on the canvas | `opnet.test.mjs`, browser step 2 |
| Choose Individual Statistics (tree, group/name, dot for partial) | `StatisticsPanel.tsx`; registry from `GET /api/opnet/v1/statistics`, else built-in registry (`lib/opnet/registry.ts`) | done (UI). Statistics are stored as probes in `project.opnet.probes[scenario]` | `opnet.test.mjs` registry tests, browser step 4 |
| Change Collection Mode (all values / sample / bucket / glitch removal; bucket max,min,sum,count,mean,time average,sum/time,summary; every n s / n values / total n; reset) | collection-mode editor; `lib/opnet/stats.ts: applyMode` reduces the stored series | partial: NetLab engines sample at a fixed step, so the mode is applied **client-side when drawing**, not at collection time; the stored run keeps the raw series. Backend-side collection is a contract item (below) | `opnet.test.mjs` "collection modes" (hand-computed buckets) |
| Statistics "planned" names (TCP cwnd, OSPF hello traffic, Ethernet load, ...) | listed in the tree, disabled and badged `planned` | not-possible-yet: no collector in result JSON (doc 04 backlog) | registry test asserts at least one planned entry |
| Results Browser: vector graphs, scalar table, compare scenarios | `ResultsBrowser.tsx`: line charts of the stored run (`extractVectors`), scalar table n/min/max/mean/std/last per object with CSV export (op_cvov-like), compare tab (several runs overlaid + Δ vs baseline) | done for the statistics NetLab stores; each run shows its data source (`measured` for mininet, `analytic`, `simulated` for ns-3) | `opnet.test.mjs` summarize/scalar/compare, browser step 5 |
| Topology > Fail Selected Objects / Recover Selected / Recover All | `TopologyPanel.tsx`: node = all incident links down, link = itself; goes through `updateLink`, so a running network is changed live | done | browser step 6, `nodeFailed` test |
| Failure/Recovery object as a reusable named schedule (doc 04 backlog 9) | `project.opnet.schedules`; "Apply" expands to ordinary `link_down/link_up` scenario events (`scheduleEvents`/`applySchedule`, deduplicated); random MTBF/MTTR stays in the scenario editor | partial: stored once in the project and applied (copied) to any scenario; scenarios do not reference it by name, so editing a schedule does not update scenarios already applied | `opnet.test.mjs` failure schedule |
| Attribute editor: promote / hide / defaults / derived value | `AttributesPanel.tsx`, `lib/opnet/attributes.ts`: explicit vs default vs built-in source, star = promote (pinned section), eye = hide, "Set default" (per kind), "Reset", multi-object edit, "Select similar" | partial: attribute set is the NetLab-meaningful subset (IP forwarding, gateway, STP, SSID, link bw/delay/jitter/loss/queue/qdisc/medium/condition), not OPNET's full attribute tree; "derived models" are only the `config.opnet_model` label | `opnet.test.mjs` attributes + new-object defaults, browser step 7 |
| New objects inherit defaults | small additive hooks in `store.ts` (`addDevice`, `addLink`) via `applyDeviceDefaults` / `newLinkDefaults`; no-op when nothing is configured | done | `opnet.test.mjs` "new objects inherit" |
| Application Config / Profile Config / Task Config | `TrafficPanel.tsx`, `lib/opnet/traffic.ts`: OPNET preset rows (Web Browsing Heavy/Light, Email, FTP, VoIP PCM/GSM, Video Conferencing, ...), profiles (start, duration, repetitions, inter-repetition, Simultaneous / Serial (Ordered) / Serial (Random, seeded)), tasks with phases, custom applications | partial: each definition maps onto an existing scenario app type (http/ftp/voip/video/tcp/udp) with NetLab parameters, **not** OPNET's stochastic application models. "GSM quality" voice maps to G.729; custom applications collapse to one TCP transfer of the summed phase bytes. Serial (Random) uses a seeded deterministic shuffle (no `random`) | `opnet.test.mjs` traffic test, browser step 8 |
| Application Deployment (supported profiles, destination preferences) | Deployment tab: clients x servers (round-robin destination), `deployProfile` replaces apps previously generated from the same profile and leaves hand-made apps alone | done (expands into plain `scenario.apps`) | `opnet.test.mjs`, browser step 8 |
| Object Palette with vendor/model categories | `PalettePanel.tsx`, `lib/opnet/palette.ts`: Cisco (CS_7507, CS_7206, CS_12008, CS_2621, CS_6509, CS_3560G), Juniper, HP, Foundry, Extreme, Generic; link models 10BaseT ... 10Gbps, PPP_DS0/DS1/E1/E3/DS3/OC3/OC12/OC48, 56K, Wi-Fi | partial: a "model" is a **label** (`config.opnet_model`) on the closest NetLab device type (FRR router / OVS switch / host); port mixes are not modelled. Link rates are the standard line rates, delay is the NetLab default 1 ms. Placement is click-to-add at a free grid slot, not drag from the palette | `opnet.test.mjs` palette test, browser step 9 |
| Rapid Configuration, Subnets, logical subnets, world map | not done | not-possible-in-this-slice (`lab/topogen.py` exists for rapid configuration; no subnet hierarchy in the model) | |
| Probe-driven collection at run time (only selected statistics are stored) | not done | deferred to the backend contract: the run API ignores `project.opnet.probes` today | |

## Honesty notes

* All numbers shown in the Results Browser are read from the stored result JSON of real runs. Nothing is generated by the UI.
  The data-source badge is derived from the engine (`mininet` = measured, `analytic` = formula model, `ns3` = simulated).
* The "mock" in the feature flag below is only a **registry** of statistic names/units (static metadata). It contains no measurements.
* OPNET statistic names are used for the vocabulary (`<Group>.<Name> (unit)`); each available one is documented with the NetLab
  result field it reads (`registry.ts`). `Routing.Convergence Duration` is NetLab's name, the OPNET equivalent is `ospf.Router Convergence Duration`.

## API contract `/api/opnet/v1` (versioned; the `framework` agent may implement it)

The UI works without any of these (feature flag, below). Version field `version: 1`. All bodies JSON.

| Method + path | Request | Response | UI usage today |
|---|---|---|---|
| `GET /api/opnet/v1/statistics` | - | `{version:1, groups:[{group, stats:[StatDef]}]}` | **called**; malformed or 404 falls back to the built-in registry |
| `PUT /api/opnet/v1/projects/{p}/scenarios/{s}/probes` | `{probes:[Probe]}` | `{ok:true}` | called best-effort after each edit (project stays the source of truth) |
| `GET /api/opnet/v1/projects/{p}/scenarios/{s}/probes` | - | `{probes:[Probe]}` | not called |
| `POST /api/opnet/v1/projects/{p}/scenarios/diff` | `{a, b}` | `{changes:[{path, kind:'added'\|'removed'\|'changed', a?, b?}]}` | not called (client-side diff) |
| `GET /api/opnet/v1/results/{p}/{run_id}/vectors?stat=&object=` | - | `{vectors:[{stat, object, unit, source, points:[[t,v]]}]}` | not called (derived from `/api/runs/{p}/{id}`) |
| `GET /api/opnet/v1/results/{p}/{run_id}/scalars` | - | `{scalars:[{stat, object, unit, n, min, max, mean, std, last, source}]}` | not called |
| `POST /api/opnet/v1/results/compare` | `{project, runs:[id], stat}` | `{series:[{run_id, object, points}]}` | not called |

Types:

```ts
StatDef  = { id: "<Group>.<Name>", group, name, unit, scope: "global"|"node"|"link"|"flow",   // "flow" is a NetLab extension
             kind: "vector"|"scalar"|"both", availability: "available"|"planned",
             default_mode: CollectionMode, description? }
CollectionMode = { capture: "all"|"sample"|"bucket"|"glitch",
                   bucket?: "max"|"min"|"sum"|"count"|"mean"|"time_avg"|"sum_per_time"|"summary",
                   every?: { kind: "seconds"|"values"|"total", n: number }, reset?: boolean }
Probe    = { stat: "<Group>.<Name>", object: "*" | "<object id>", mode: CollectionMode }
source   = "measured" | "analytic" | "simulated"   // required on every number; never "random"
```

Project metadata persisted in the project JSON (kept by the backend because unknown top-level keys are preserved):
`project.opnet = {version:1, probes, attrs:{device,link}, schedules, applications, profiles, tasks, deployments, link_model}`.

### Feature flag

`localStorage["netlab.opnet.backend"]` (or `?opnet=` in the URL; also a selector in the workbench header):

* `auto` (default): try the endpoint, fall back to the built-in registry; the header shows `contract: backend` or `contract: mock`.
* `mock`: never call `/api/opnet/v1`.
* `real`: call it and surface errors (no fallback).

## Verification

* `cd lab/ui && npm test` -> 136 pass (incl. `tests/opnet.test.mjs`, 11 new tests, hand-computed expectations).
* `npm run build` (tsc + vite) clean; `lab/web-react` rebuilt and committed.
* `node tests/opnet.browser.mjs` (Playwright + local Chrome, review server `python -m lab.ui.tests.server`): 9 steps pass; screenshots
  are written to `/tmp/netlab-opnet-browser/` (not committed).
* `node tests/results.browser.mjs`: all 14 existing steps still pass.
* `node tests/scenario.browser.mjs` fails at its first VoIP step on this branch **and on the baseline source**: the test looks for the
  option "VoIP" while `lib/scenario.ts` labels it "VoIP (model)". Pre-existing, not touched here.
