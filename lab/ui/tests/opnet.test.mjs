import test from 'node:test'
import assert from 'node:assert/strict'
import { BUILTIN_STATS, builtinRegistry, isRegistry, statLabel } from '../.test-build/opnet/registry.js'
import { applyMode, extractVectors, scalarTable, summarize, compareSeries, sourceOf } from '../.test-build/opnet/stats.js'
import { duplicateScenario, diffScenarios, scheduleEvents, applySchedule, nodeFailed, metaOf, renameScenario, setProbes, uniqueName } from '../.test-build/opnet/model.js'
import { ATTRS, effective, setDefault, setFlag, setAttr, resetToDefault, similarDevices, parseInput, isFlag } from '../.test-build/opnet/attributes.js'
import { APP_PRESETS, expandDeployment, deployProfile, seedPresets } from '../.test-build/opnet/traffic.js'
import { linkParamsOf, LINK_MODELS, NODE_MODELS } from '../.test-build/opnet/palette.js'

const project = () => ({
  version: 1, name: 'p', devices: {
    r1: { id: 1, type: 'router', x: 0, y: 0, config: {} }, r2: { id: 2, type: 'router', x: 1, y: 0, config: {} },
    h1: { id: 3, type: 'host', x: 0, y: 1, config: {} }, h2: { id: 4, type: 'host', x: 1, y: 1, config: {} },
  },
  links: {
    l1: { a: { dev: 'r1', port: 1 }, b: { dev: 'r2', port: 1 }, params: { bw: 100, delay: '1ms', jitter: '0ms', loss: 0, queue: 1000 }, up: true },
    l2: { a: { dev: 'h1', port: 1 }, b: { dev: 'r1', port: 2 }, params: { bw: 10, delay: '1ms', jitter: '0ms', loss: 0, queue: 1000 }, up: true },
    l3: { a: { dev: 'h2', port: 1 }, b: { dev: 'r2', port: 2 }, params: { bw: 10, delay: '1ms', jitter: '0ms', loss: 0, queue: 1000 }, up: true },
  },
  p4_programs: {}, controllers: {},
  scenarios: { base: { duration: 20, apps: [{ id: 'a1', type: 'udp', src: 'h1', dst: 'h2', rate: '1Mbps' }], events: [] } },
})

test('registry: unique ids, names follow <Group>.<Name>, planned entries flagged', () => {
  const ids = BUILTIN_STATS.map((s) => s.id)
  assert.equal(new Set(ids).size, ids.length)
  for (const s of BUILTIN_STATS) assert.equal(s.id, `${s.group}.${s.name}`)
  assert.ok(BUILTIN_STATS.some((s) => s.availability === 'planned'))
  assert.ok(isRegistry(builtinRegistry()))
  assert.ok(!isRegistry({ version: 2, groups: [] }))
  assert.equal(statLabel({ group: 'IP', name: 'Traffic Received', unit: 'packets/sec' }), 'IP.Traffic Received (packets/sec)')
})

test('every available vector stat in the registry is extractable from a run', () => {
  const run = {
    run_id: 'r', scenario_name: 'base', engine: 'mininet', created: 0, duration: 4, status: 'done',
    flows: { f1: { type: 'udp', src: 'h1', dst: 'h2', summary: {}, series: [{ t: 1, thr_bps: 100, delay_ms: 2, jitter_ms: 1, loss_pct: 0, rtt_ms: 4 }] } },
    links: { l1: [{ t: 1, util: 0.5, ab_bps: 5, ba_bps: 6, queue_ab: 1, queue_ba: 2 }] },
    nodes: { r1: [{ t: 1, routes: 3, fwd_pps: 1, rx_pps: 2, tx_pps: 3, noroute: 0, discards: 0 }] },
  }
  for (const s of BUILTIN_STATS.filter((s) => s.availability === 'available' && s.kind !== 'scalar')) {
    assert.ok(extractVectors(run, s.id).length > 0, s.id)
  }
  assert.equal(extractVectors(run, 'Traffic Sink.End-to-End Delay')[0].points[0].v, 0.002)
  assert.equal(extractVectors(run, 'Traffic Sink.Throughput')[0].source, 'measured')
  assert.equal(sourceOf('analytic'), 'analytic')
  assert.equal(sourceOf('ns3'), 'simulated')
})

test('collection modes: hand-computed values', () => {
  const pts = [0, 1, 2, 3, 4, 5, 6, 7].map((t) => ({ t, v: t + 1 })) // 1..8
  assert.equal(applyMode(pts, { capture: 'all' }, 8)[0].points.length, 8)
  assert.deepEqual(applyMode(pts, { capture: 'sample', every: { kind: 'values', n: 3 } }, 8)[0].points.map((p) => p.v), [1, 4, 7])
  assert.deepEqual(applyMode(pts, { capture: 'sample', every: { kind: 'seconds', n: 4 } }, 8)[0].points.map((p) => p.v), [1, 5])
  const sum = applyMode(pts, { capture: 'bucket', bucket: 'sum', every: { kind: 'values', n: 4 } }, 8)[0].points
  assert.deepEqual(sum.map((p) => p.v), [10, 26])
  const mean = applyMode(pts, { capture: 'bucket', bucket: 'mean', every: { kind: 'total', n: 2 } }, 8)[0].points
  assert.deepEqual(mean.map((p) => p.v), [2.5, 6.5])
  const rate = applyMode(pts, { capture: 'bucket', bucket: 'sum_per_time', every: { kind: 'seconds', n: 4 } }, 8)[0].points
  assert.deepEqual(rate.map((p) => p.v), [10 / 4, 26 / 4])
  const max = applyMode(pts, { capture: 'bucket', bucket: 'max', every: { kind: 'seconds', n: 4 } }, 8)[0].points
  assert.deepEqual(max.map((p) => p.v), [4, 8])
  const cnt = applyMode(pts, { capture: 'bucket', bucket: 'count', every: { kind: 'seconds', n: 4 } }, 8)[0].points
  assert.deepEqual(cnt.map((p) => p.v), [4, 4])
  const sm = applyMode(pts, { capture: 'bucket', bucket: 'summary', every: { kind: 'total', n: 2 } }, 8)
  assert.deepEqual(sm.map((s) => s.derived), ['mean', 'min', 'max', 'std'])
  assert.deepEqual(sm[1].points.map((p) => p.v), [1, 5])
  // time average: value 2 held 1s then 10 held 3s -> (2*1+10*3)/4 = 8
  const ta = applyMode([{ t: 0, v: 2 }, { t: 1, v: 10 }], { capture: 'bucket', bucket: 'time_avg', every: { kind: 'total', n: 1 } }, 4)[0].points
  assert.equal(ta.length, 1)
  assert.equal(ta[0].v, 8)
})

test('summarize matches hand-computed mean/std', () => {
  const s = summarize([{ t: 0, v: 2 }, { t: 1, v: 4 }, { t: 2, v: 6 }])
  assert.equal(s.mean, 4)
  assert.equal(s.std, 2)
  assert.equal(s.min, 2)
  assert.equal(s.max, 6)
  assert.equal(s.last, 6)
})

test('scalar table + compare series', () => {
  const mk = (name, v) => ({ run_id: name, scenario_name: name, engine: 'analytic', created: 0, duration: 3, status: 'done', flows: { f: { type: 'udp', src: 'a', dst: 'b', summary: {}, series: [{ t: 1, thr_bps: v }, { t: 2, thr_bps: v * 2 }] } }, convergence: [{ t: 5, action: 'link_down', link: 'l1', converged_s: 1.5, last_change: 6.5, devices: [] }] })
  const a = mk('A', 10), b = mk('B', 20)
  const rows = scalarTable(a, ['Traffic Sink.Throughput', 'Routing.Convergence Duration'], (id) => (id.startsWith('Routing') ? 'global' : 'flow'))
  assert.equal(rows[0].mean, 15)
  assert.equal(rows[1].last, 1.5)
  assert.equal(rows[0].source, 'analytic')
  const cmp = compareSeries([a, b], 'Traffic Sink.Throughput', { capture: 'all' })
  assert.equal(cmp.length, 2)
  assert.match(cmp[1].object, /^B/)
})

test('scenario duplicate copies everything incl. probes; rename; diff by app id', () => {
  const p = project()
  setProbes(p, 'base', [{ stat: 'IP.Traffic Received', object: '*', mode: { capture: 'all' } }])
  const name = duplicateScenario(p, 'base')
  assert.equal(name, 'base_copy')
  assert.deepEqual(p.scenarios.base_copy, p.scenarios.base)
  assert.notEqual(p.scenarios.base_copy.apps, p.scenarios.base.apps)
  assert.equal(metaOf(p).probes.base_copy.length, 1)
  assert.equal(duplicateScenario(p, 'base', 'base_copy'), null)
  assert.equal(uniqueName(['a', 'a_copy'], 'a'), 'a_copy2')
  p.scenarios.base_copy.apps[0].rate = '5Mbps'
  p.scenarios.base_copy.duration = 30
  const d = diffScenarios(p, 'base', 'base_copy')
  assert.deepEqual(d.map((x) => [x.path, x.kind, x.a, x.b]).sort(), [['/apps[id=a1]/rate', 'changed', '1Mbps', '5Mbps'], ['/duration', 'changed', 20, 30]].sort())
  assert.ok(renameScenario(p, 'base_copy', 'faster'))
  assert.ok(p.scenarios.faster && metaOf(p).probes.faster)
  assert.ok(!renameScenario(p, 'faster', 'bad name!'))
})

test('failure schedule expands links/nodes into link_down/link_up events and dedupes', () => {
  const p = project()
  const s = { name: 's', items: [{ target: 'node:r1', fail_at: 5, recover_after: 3 }, { target: 'link:l3', fail_at: 10, recover_after: null }] }
  const ev = scheduleEvents(p, s, 20)
  assert.deepEqual(ev.filter((e) => e.t === 5).map((e) => e.link).sort(), ['l1', 'l2'])
  assert.deepEqual(ev.filter((e) => e.t === 8).map((e) => e.action), ['link_up', 'link_up'])
  assert.equal(ev.filter((e) => e.t === 10).length, 1)
  assert.equal(applySchedule(p, 'base', s), 5)
  assert.equal(applySchedule(p, 'base', s), 0)
  assert.equal(scheduleEvents(p, s, 6).length, 2)
  assert.ok(!nodeFailed(p, 'r1'))
  p.links.l1.up = false
  assert.ok(!nodeFailed(p, 'r1')) // l2 still up
  p.links.l2.up = false
  assert.ok(nodeFailed(p, 'r1'))
  assert.ok(nodeFailed(p, 'h1'))
  assert.ok(!nodeFailed(p, 'h2'))
})

test('attributes: explicit > default > built-in; promote/hide; reset; select similar', () => {
  const p = project()
  const fwd = ATTRS.find((a) => a.key === 'ip_forward')
  const bw = ATTRS.find((a) => a.key === 'bw')
  assert.deepEqual(effective(p, fwd, 'r1'), { value: false, source: 'built-in' })
  setDefault(p, fwd, true)
  assert.deepEqual(effective(p, fwd, 'r1'), { value: true, source: 'default' })
  setAttr(p, fwd, ['r1'], false)
  assert.deepEqual(effective(p, fwd, 'r1'), { value: false, source: 'explicit' })
  resetToDefault(p, fwd, ['r1'])
  assert.equal(p.devices.r1.config.ip_forward, true)
  setFlag(p, bw, 'promoted', true)
  assert.ok(isFlag(p, bw, 'promoted') && !isFlag(p, bw, 'hidden'))
  setFlag(p, bw, 'promoted', false)
  assert.ok(!isFlag(p, bw, 'promoted'))
  setAttr(p, bw, ['l1', 'l2'], 42)
  assert.equal(p.links.l2.params.bw, 42)
  assert.deepEqual(similarDevices(p, 'r1').sort(), ['r1', 'r2'])
  assert.equal(parseInput(bw, 'abc'), undefined)
  assert.equal(parseInput(bw, '2.5'), 2.5)
})

test('traffic: deployment expands profile x clients, honours offsets, modes, repetitions', () => {
  const p = project()
  seedPresets(p)
  const defs = Object.fromEntries(APP_PRESETS.map((a) => [a.name, a]))
  const prof = { name: 'eng', start: 2, duration: null, repetitions: 1, inter_repetition: 0, mode: 'simultaneous', apps: [{ app: 'Web Browsing (Light HTTP1.1)', start_offset: 1, duration: 5 }, { app: 'Voice over IP Call (PCM Quality)', start_offset: 0, duration: null }] }
  const apps = expandDeployment(p, defs, prof, { profile: 'eng', clients: ['h1', 'h2'], servers: ['h2', 'h1'] }, 20)
  assert.equal(apps.length, 4)
  assert.equal(apps[0].type, 'http'); assert.equal(apps[0].start, 3); assert.equal(apps[0].stop, 8)
  assert.equal(apps[1].type, 'voip'); assert.equal(apps[1].start, 2); assert.equal(apps[1].stop, 20)
  assert.equal(new Set(apps.map((a) => a.id)).size, 4)
  const serial = expandDeployment(p, defs, { ...prof, mode: 'serial_ordered', apps: [{ app: 'Web Browsing (Light HTTP1.1)', start_offset: 0, duration: 4 }, { app: 'Web Browsing (Heavy HTTP1.1)', start_offset: 0, duration: 4 }] }, { profile: 'eng', clients: ['h1'], servers: ['h2'] }, 20)
  assert.deepEqual(serial.map((a) => [a.start, a.stop]), [[2, 6], [6, 10]])
  const reps = expandDeployment(p, defs, { ...prof, repetitions: 3, inter_repetition: 2, apps: [{ app: 'Email (Light)', start_offset: 0, duration: 3 }] }, { profile: 'eng', clients: ['h1'], servers: ['h2'] }, 20)
  assert.deepEqual(reps.map((a) => a.start), [2, 7, 12])
  const rnd1 = expandDeployment(p, defs, { ...prof, mode: 'serial_random' }, { profile: 'eng', clients: ['h1'], servers: ['h2'] }, 20)
  const rnd2 = expandDeployment(p, defs, { ...prof, mode: 'serial_random' }, { profile: 'eng', clients: ['h1'], servers: ['h2'] }, 20)
  assert.deepEqual(rnd1, rnd2) // seeded, reproducible
  // deployProfile is idempotent and does not touch hand-made apps
  const q = project(); seedPresets(q)
  const mm = q.opnet
  mm.profiles.eng = prof; mm.deployments.eng = { profile: 'eng', clients: ['h1'], servers: ['h2'] }
  assert.equal(deployProfile(q, 'base', 'eng'), 2)
  assert.equal(deployProfile(q, 'base', 'eng'), 2)
  assert.equal(q.scenarios.base.apps.length, 3)
  assert.equal(q.scenarios.base.apps[0].id, 'a1')
})

test('palette: link rates are standard line rates and within model limits', () => {
  const by = Object.fromEntries(LINK_MODELS.map((l) => [l.id, l]))
  assert.equal(by.PPP_DS1.bw, 1.544); assert.equal(by.PPP_DS3.bw, 44.736); assert.equal(by.PPP_OC3.bw, 155.52)
  for (const l of LINK_MODELS) assert.ok(l.bw >= 1e-6 && l.bw <= 10000)
  assert.equal(linkParamsOf(by.wifi).medium, 'wifi')
  assert.ok(NODE_MODELS.some((m) => m.vendor === 'Cisco') && NODE_MODELS.some((m) => m.vendor === 'Juniper'))
})

test('new objects inherit attribute defaults and the active link model', async () => {
  const { newLinkDefaults, applyDeviceDefaults } = await import('../.test-build/opnet/attributes.js')
  const p = project()
  assert.deepEqual(newLinkDefaults(p), {}) // nothing configured: behaviour unchanged
  setDefault(p, ATTRS.find((a) => a.key === 'queue'), 250)
  assert.deepEqual(newLinkDefaults(p), { queue: 250 })
  p.opnet.link_model = 'PPP_DS1'
  assert.deepEqual(newLinkDefaults(p), { queue: 250, bw: 1.544, delay: '1ms' })
  assert.equal(newLinkDefaults(p, true).bw, undefined) // wifi station: rate from radio model
  setDefault(p, ATTRS.find((a) => a.key === 'ip_forward'), true)
  p.devices.r3 = { id: 9, type: 'router', x: 0, y: 0, config: {} }
  applyDeviceDefaults(p, 'r3')
  assert.equal(p.devices.r3.config.ip_forward, true)
  p.devices.h3 = { id: 10, type: 'host', x: 0, y: 0, config: { ip_forward: false } }
  applyDeviceDefaults(p, 'h3')
  assert.equal(p.devices.h3.config.ip_forward, false) // explicit value kept
})
