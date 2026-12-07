import type { RunResult } from '../types'
import type { CollectionMode, DataSource, ScalarRow, StatScope, VectorSeries } from './types.js'

type Pt = { t: number; v: number }

export const sourceOf = (engine?: string): DataSource => (engine === 'mininet' || engine === 'emulation' ? 'measured' : engine === 'ns3' ? 'simulated' : 'analytic')

const num = (v: unknown): v is number => typeof v === 'number' && Number.isFinite(v)

function flowVec(run: RunResult, stat: string, unit: string, pick: (p: RunResult['flows'][string]['series'][number]) => number | null | undefined, scale = 1): VectorSeries[] {
  const out: VectorSeries[] = []
  for (const [fid, flow] of Object.entries(run.flows || {})) {
    if (flow.hidden) continue
    const points: Pt[] = []
    for (const p of flow.series || []) {
      const v = pick(p)
      if (num(v)) points.push({ t: p.t, v: v * scale })
    }
    if (points.length) out.push({ stat, object: flow.label || fid, unit, points, source: sourceOf(run.engine) })
  }
  return out
}

function linkVec(run: RunResult, stat: string, unit: string, pick: (p: NonNullable<RunResult['links']>[string][number]) => number | null | undefined): VectorSeries[] {
  const out: VectorSeries[] = []
  for (const [lid, pts] of Object.entries(run.links || {})) {
    const points: Pt[] = []
    for (const p of pts) {
      const v = pick(p)
      if (num(v)) points.push({ t: p.t, v })
    }
    if (points.length) out.push({ stat, object: lid, unit, points, source: sourceOf(run.engine) })
  }
  return out
}

function nodeVec(run: RunResult, stat: string, unit: string, key: 'routes' | 'fwd_pps' | 'rx_pps' | 'tx_pps' | 'noroute'): VectorSeries[] {
  const out: VectorSeries[] = []
  for (const [name, pts] of Object.entries(run.nodes || {})) {
    const points = pts.filter((p) => num(p[key])).map((p) => ({ t: p.t, v: p[key] }))
    if (points.length) out.push({ stat, object: name, unit, points, source: sourceOf(run.engine) })
  }
  return out
}

/** Vector (time series) statistics derivable from the stored result JSON. Real data only. */
export function extractVectors(run: RunResult, stat: string): VectorSeries[] {
  switch (stat) {
    case 'Traffic Sink.Throughput': return flowVec(run, stat, 'bits/sec', (p) => p.thr_bps)
    case 'Traffic Sink.End-to-End Delay': return flowVec(run, stat, 'sec', (p) => p.delay_ms, 1e-3)
    case 'Traffic Sink.Delay Variation': return flowVec(run, stat, 'sec', (p) => p.jitter_ms, 1e-3)
    case 'Traffic Sink.Packet Loss': return flowVec(run, stat, '%', (p) => p.loss_pct)
    case 'TCP Connection.Segment Round Trip Time': return flowVec(run, stat, 'sec', (p) => p.rtt_ms, 1e-3)
    case 'point-to-point.Utilization': return linkVec(run, stat, 'fraction', (p) => p.util)
    case 'point-to-point.Throughput (a to b)': return linkVec(run, stat, 'bits/sec', (p) => p.ab_bps)
    case 'point-to-point.Throughput (b to a)': return linkVec(run, stat, 'bits/sec', (p) => p.ba_bps)
    case 'point-to-point.Queue Size (a to b)': return linkVec(run, stat, 'packets', (p) => p.queue_ab)
    case 'point-to-point.Queue Size (b to a)': return linkVec(run, stat, 'packets', (p) => p.queue_ba)
    case 'IP.Routing Table Size': return nodeVec(run, stat, 'routes', 'routes')
    case 'IP.Traffic Received': return nodeVec(run, stat, 'packets/sec', 'rx_pps')
    case 'IP.Traffic Sent': return nodeVec(run, stat, 'packets/sec', 'tx_pps')
    case 'IP.Traffic Forwarded': return nodeVec(run, stat, 'packets/sec', 'fwd_pps')
    case 'IP.Traffic Dropped (No Route)': return nodeVec(run, stat, 'packets/sec', 'noroute')
    default: return []
  }
}

/** Single-value (scalar) statistics that exist only as summaries in the result JSON. */
export function extractScalarOnly(run: RunResult): ScalarRow[] {
  const src = sourceOf(run.engine)
  const rows: ScalarRow[] = []
  const one = (stat: string, object: string, unit: string, scope: StatScope, v: unknown) => {
    if (num(v)) rows.push({ stat, object, unit, n: 1, min: v, max: v, mean: v, std: 0, last: v, source: src, scope })
  }
  for (const [i, c] of (run.convergence || []).entries()) one('Routing.Convergence Duration', `${c.action} ${c.link} @${c.t}s (#${i + 1})`, 'sec', 'global', c.converged_s)
  for (const [aid, app] of Object.entries(run.apps || {})) {
    if (app.type === 'voip') one('Voice.MOS Value', aid, 'MOS', 'flow', app.avg_mos)
    if (app.type === 'http') one('HTTP.Page Response Time', aid, 'sec', 'flow', app.avg_page_s)
    if (app.type === 'ftp') one('Ftp.Download Response Time', aid, 'sec', 'flow', app.transfer_s)
  }
  return rows
}

export function summarize(points: Pt[]) {
  const n = points.length
  if (!n) return { n: 0, min: NaN, max: NaN, mean: NaN, std: NaN, last: NaN }
  let min = Infinity, max = -Infinity, sum = 0
  for (const p of points) { min = Math.min(min, p.v); max = Math.max(max, p.v); sum += p.v }
  const mean = sum / n
  const std = n > 1 ? Math.sqrt(points.reduce((a, p) => a + (p.v - mean) ** 2, 0) / (n - 1)) : 0
  return { n, min, max, mean, std, last: points[n - 1].v }
}

/** op_cvov-style scalar table (n, min, max, mean, std, last) for every vector of the given stats + scalar-only values. */
export function scalarTable(run: RunResult, statIds: string[], scopeOf: (id: string) => StatScope): ScalarRow[] {
  const rows: ScalarRow[] = []
  for (const id of statIds) {
    for (const v of extractVectors(run, id)) {
      const s = summarize(v.points)
      if (s.n) rows.push({ stat: id, object: v.object, unit: v.unit, scope: scopeOf(id), source: v.source, ...s })
    }
  }
  const only = extractScalarOnly(run)
  for (const r of only) if (statIds.includes(r.stat)) rows.push(r)
  return rows
}

/** Apply an OPNET collection mode to a stored vector. 'summary' returns several derived series. */
export function applyMode(points: Pt[], mode: CollectionMode, duration: number): { derived?: string; points: Pt[] }[] {
  if (!points.length) return [{ points: [] }]
  const pts = [...points].sort((a, b) => a.t - b.t)
  if (mode.capture === 'all') return [{ points: pts }]
  if (mode.capture === 'glitch') {
    // glitch removal: successive values at the same time keep only the last one
    const out: Pt[] = []
    for (const p of pts) {
      if (out.length && out[out.length - 1].t === p.t) out[out.length - 1] = p
      else out.push(p)
    }
    return [{ points: out }]
  }
  const every = mode.every ?? { kind: 'total', n: 100 }
  const n = Math.max(1, Math.floor(every.n) || 1)
  if (mode.capture === 'sample') {
    if (every.kind === 'values') return [{ points: pts.filter((_, i) => i % n === 0) }]
    const step = every.kind === 'seconds' ? n : Math.max(duration, pts[pts.length - 1].t) / n
    const out: Pt[] = []
    let next = pts[0].t
    for (const p of pts) if (p.t >= next - 1e-9) { out.push(p); next = p.t + step }
    return [{ points: out }]
  }
  // bucket
  const t0 = pts[0].t, tEnd = Math.max(duration, pts[pts.length - 1].t)
  const buckets: Pt[][] = []
  let width = 0
  if (every.kind === 'values') {
    for (let i = 0; i < pts.length; i += n) buckets.push(pts.slice(i, i + n))
    width = (pts[pts.length - 1].t - t0) / Math.max(1, buckets.length)
  } else {
    const count = every.kind === 'total' ? n : Math.max(1, Math.ceil((tEnd - t0) / n))
    width = every.kind === 'total' ? (tEnd - t0) / count || 1 : n
    for (let i = 0; i < count; i++) buckets.push([])
    for (const p of pts) buckets[Math.min(count - 1, Math.max(0, Math.floor((p.t - t0) / width)))].push(p)
  }
  const modeName = mode.bucket ?? 'mean'
  const at = (k: number, bucket: Pt[]) => (every.kind === 'values' ? bucket[bucket.length - 1].t : t0 + (k + 1) * width)
  const reduce = (kind: Exclude<typeof modeName, 'summary'>): Pt[] => {
    const out: Pt[] = []
    buckets.forEach((b, k) => {
      if (!b.length) return
      const s = summarize(b)
      let v: number
      switch (kind) {
        case 'max': v = s.max; break
        case 'min': v = s.min; break
        case 'sum': v = b.reduce((a, p) => a + p.v, 0); break
        case 'count': v = b.length; break
        case 'mean': v = s.mean; break
        case 'sum_per_time': v = b.reduce((a, p) => a + p.v, 0) / width; break
        case 'time_avg': {
          // value held until the next sample (duration weighted)
          let acc = 0, span = 0
          for (let i = 0; i < b.length; i++) {
            const nextT = i + 1 < b.length ? b[i + 1].t : (buckets[k + 1]?.[0]?.t ?? at(k, b))
            const dt = Math.max(nextT - b[i].t, 0)
            acc += b[i].v * dt; span += dt
          }
          v = span > 0 ? acc / span : s.mean
          break
        }
      }
      out.push({ t: at(k, b), v })
    })
    return out
  }
  if (modeName === 'summary') {
    const out: { derived?: string; points: Pt[] }[] = (['mean', 'min', 'max'] as const).map((k) => ({ derived: k, points: reduce(k) }))
    out.push({ derived: 'std', points: buckets.flatMap((b, k) => (b.length ? [{ t: at(k, b), v: summarize(b).std }] : [])) })
    return out
  }
  return [{ points: reduce(modeName) }]
}

/** Compare scenarios: align same stat+object across runs. Returns series named "<scenario>: <object>". */
export function compareSeries(runs: RunResult[], stat: string, mode: CollectionMode): VectorSeries[] {
  const out: VectorSeries[] = []
  for (const run of runs) {
    for (const v of extractVectors(run, stat)) {
      for (const r of applyMode(v.points, mode, run.duration || 0)) {
        out.push({ ...v, object: `${run.scenario_name} · ${v.object}${r.derived ? ` [${r.derived}]` : ''}`, points: r.points, derived: r.derived })
      }
    }
  }
  return out
}
