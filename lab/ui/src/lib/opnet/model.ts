/** Pure project-model helpers (operate on a draft Project, as passed by store.mutate). */
import type { Project, Scenario, ScenarioEvent } from '../types'
import type { DiffEntry, FailureSchedule, OpnetMeta, OpnetProject, Probe, ScenarioRow } from './types.js'

export const SCENARIO_NAME_RE = /^[A-Za-z0-9_-]{1,32}$/

export const emptyMeta = (): OpnetMeta => ({
  version: 1, probes: {}, attrs: { device: {}, link: {} }, schedules: {}, applications: {}, profiles: {}, tasks: {}, deployments: {},
})

/** read-only accessor (never mutates) */
export function metaOf(p: Project): OpnetMeta {
  const m = (p as OpnetProject).opnet
  if (!m || m.version !== 1) return emptyMeta()
  const base = emptyMeta()
  return { ...base, ...m, attrs: { device: { ...m.attrs?.device }, link: { ...m.attrs?.link } } }
}

/** mutating accessor for use inside store.mutate */
export function ensureMeta(p: Project): OpnetMeta {
  const q = p as OpnetProject
  q.opnet = metaOf(p)
  return q.opnet
}

export const clone = <T,>(x: T): T => JSON.parse(JSON.stringify(x))

/** "<stem>_copy", then "<stem>_copy2", ... (names stay within SCENARIO_NAME_RE length) */
export function uniqueName(existing: Iterable<string>, base: string): string {
  const set = new Set(existing)
  const stem = base.replace(/_copy\d*$/, '').slice(0, 26)
  if (!set.has(`${stem}_copy`)) return `${stem}_copy`
  let i = 2
  while (set.has(`${stem}_copy${i}`)) i++
  return `${stem}_copy${i}`
}

export function duplicateScenario(p: Project, from: string, to?: string): string | null {
  const src = p.scenarios[from]
  if (!src) return null
  const name = to && SCENARIO_NAME_RE.test(to) ? to : uniqueName(Object.keys(p.scenarios), from)
  if (p.scenarios[name]) return null
  p.scenarios[name] = clone(src)
  const m = ensureMeta(p)
  if (m.probes[from]) m.probes[name] = clone(m.probes[from])
  return name
}

export function renameScenario(p: Project, from: string, to: string): boolean {
  if (!p.scenarios[from] || p.scenarios[to] || !SCENARIO_NAME_RE.test(to)) return false
  const next: Record<string, Scenario> = {}
  for (const [k, v] of Object.entries(p.scenarios)) next[k === from ? to : k] = v
  p.scenarios = next
  const m = ensureMeta(p)
  if (m.probes[from]) { m.probes[to] = m.probes[from]; delete m.probes[from] }
  return true
}

export function deleteScenario(p: Project, name: string) {
  delete p.scenarios[name]
  const m = ensureMeta(p)
  delete m.probes[name]
}

export function newScenario(p: Project, name: string, duration = 30): boolean {
  if (!SCENARIO_NAME_RE.test(name) || p.scenarios[name]) return false
  p.scenarios[name] = { duration, apps: [], events: [] }
  return true
}

export function setProbes(p: Project, scenario: string, probes: Probe[]) {
  const m = ensureMeta(p)
  if (probes.length) m.probes[scenario] = probes
  else delete m.probes[scenario]
}

export function scenarioRows(p: Project, runs: { scenario_name: string; status: string; engine: string; created: number; run_id: string }[]): ScenarioRow[] {
  const m = metaOf(p)
  return Object.entries(p.scenarios || {}).map(([name, sc]) => {
    const mine = runs.filter((r) => r.scenario_name === name).sort((a, b) => b.created - a.created)
    const done = mine.filter((r) => r.status === 'done')
    return {
      name, duration: sc.duration, apps: sc.apps?.length || 0, events: sc.events?.length || 0,
      probes: m.probes[name]?.length || 0, results: done.length,
      last_run: mine[0]?.run_id, last_status: mine[0]?.status, last_engine: mine[0]?.engine,
    }
  })
}

// ---------------- diff ("Network/Object-Attribute Difference Report") ----------------
const isObj = (x: unknown): x is Record<string, unknown> => !!x && typeof x === 'object' && !Array.isArray(x)

function keyOfItem(item: unknown, i: number): string {
  return isObj(item) && typeof item.id === 'string' ? `[id=${item.id}]` : `[${i}]`
}

export function diffValues(a: unknown, b: unknown, path = '', out: DiffEntry[] = [], limit = 500): DiffEntry[] {
  if (out.length >= limit) return out
  if (JSON.stringify(a) === JSON.stringify(b)) return out
  if (isObj(a) && isObj(b)) {
    for (const k of new Set([...Object.keys(a), ...Object.keys(b)])) {
      const p = `${path}/${k}`
      if (!(k in a)) out.push({ path: p, kind: 'added', b: b[k] })
      else if (!(k in b)) out.push({ path: p, kind: 'removed', a: a[k] })
      else diffValues(a[k], b[k], p, out, limit)
    }
    return out
  }
  if (Array.isArray(a) && Array.isArray(b)) {
    const ma = new Map(a.map((x, i) => [keyOfItem(x, i), x])), mb = new Map(b.map((x, i) => [keyOfItem(x, i), x]))
    for (const k of new Set([...ma.keys(), ...mb.keys()])) {
      const p = `${path}${k}`
      if (!ma.has(k)) out.push({ path: p, kind: 'added', b: mb.get(k) })
      else if (!mb.has(k)) out.push({ path: p, kind: 'removed', a: ma.get(k) })
      else diffValues(ma.get(k), mb.get(k), p, out, limit)
    }
    return out
  }
  out.push({ path: path || '/', kind: 'changed', a, b })
  return out
}

export const diffScenarios = (p: Project, a: string, b: string): DiffEntry[] => diffValues(p.scenarios[a] ?? {}, p.scenarios[b] ?? {})

// ---------------- failures ----------------
/** all links touching a device */
export const incidentLinks = (p: Project, dev: string): string[] =>
  Object.entries(p.links).filter(([, l]) => l.a.dev === dev || l.b.dev === dev).map(([id]) => id)

export const isLinkUp = (p: Project, id: string) => p.links[id]?.up !== false

/** A node counts as failed when it has links and every one is down (OPNET: condition = disabled). */
export function nodeFailed(p: Project, dev: string): boolean {
  const ls = incidentLinks(p, dev)
  return ls.length > 0 && ls.every((id) => !isLinkUp(p, id))
}

export function expandTarget(p: Project, target: string): string[] {
  const [kind, id] = [target.slice(0, target.indexOf(':')), target.slice(target.indexOf(':') + 1)]
  if (kind === 'link') return p.links[id] ? [id] : []
  if (kind === 'node') return incidentLinks(p, id)
  return []
}

/** failure schedule -> ordinary scenario events executed by all three engines (link_down/link_up). */
export function scheduleEvents(p: Project, s: FailureSchedule, duration: number): ScenarioEvent[] {
  const ev: ScenarioEvent[] = []
  for (const it of s.items) {
    for (const link of expandTarget(p, it.target)) {
      if (it.fail_at >= 0 && it.fail_at <= duration) ev.push({ t: it.fail_at, action: 'link_down', link })
      if (it.recover_after != null && it.recover_after > 0 && it.fail_at + it.recover_after <= duration) ev.push({ t: it.fail_at + it.recover_after, action: 'link_up', link })
    }
  }
  return ev.sort((x, y) => x.t - y.t)
}

/** append events not already present; returns number added */
export function applySchedule(p: Project, scenario: string, s: FailureSchedule): number {
  const sc = p.scenarios[scenario]
  if (!sc) return 0
  const have = new Set(sc.events.map((e) => JSON.stringify(e)))
  let n = 0
  for (const e of scheduleEvents(p, s, sc.duration)) if (!have.has(JSON.stringify(e))) { sc.events.push(e); n++ }
  sc.events.sort((a, b) => a.t - b.t)
  return n
}
