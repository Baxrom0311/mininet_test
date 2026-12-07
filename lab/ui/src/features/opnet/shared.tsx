import { useEffect, useMemo, useRef, useState } from 'react'
import { Badge } from '@/components/ui/badge'
import { api, formatApiError } from '@/lib/api'
import { fetchRegistry, type Origin } from '@/lib/opnet/client'
import { builtinRegistry, flattenRegistry } from '@/lib/opnet/registry'
import type { DataSource, StatDef, StatRegistry } from '@/lib/opnet/types'
import type { RunResult } from '@/lib/types'

export interface RegistryState { registry: StatRegistry; stats: StatDef[]; origin: Origin; note?: string; error?: string }

export function useRegistry(): RegistryState {
  const [state, setState] = useState<RegistryState>(() => {
    const r = builtinRegistry()
    return { registry: r, stats: flattenRegistry(r), origin: 'mock', note: 'loading registry' }
  })
  useEffect(() => {
    let live = true
    fetchRegistry().then(({ registry, origin, note }) => {
      if (live) setState({ registry, stats: flattenRegistry(registry), origin, note })
    }).catch((e) => {
      if (live) setState((s) => ({ ...s, error: formatApiError(e, 'registry') }))
    })
    return () => { live = false }
  }, [])
  return state
}

/** Fetch full results for the given run ids (cached while ids stay selected). */
export function useRunDetails(project: string, ids: string[]) {
  const cache = useRef<Record<string, RunResult>>({})
  const [version, bump] = useState(0)
  const [error, setError] = useState('')
  const key = ids.join('|')
  useEffect(() => {
    let live = true
    const missing = ids.filter((id) => !cache.current[id])
    if (!missing.length) return
    Promise.all(missing.map((id) => api.get<RunResult>(`/api/runs/${encodeURIComponent(project)}/${encodeURIComponent(id)}`).then((r) => { cache.current[id] = r })))
      .then(() => { if (live) { setError(''); bump((n) => n + 1) } })
      .catch((e) => { if (live) setError(formatApiError(e, 'Natijani yuklab bo‘lmadi')) })
    return () => { live = false }
  }, [project, key])
  const runs = useMemo(() => ids.map((id) => cache.current[id]).filter(Boolean) as RunResult[], [key, version])
  return { runs, error }
}

export const SOURCE_STYLE: Record<DataSource, string> = {
  measured: 'success', analytic: 'warning', simulated: 'outline',
}
export function SourceBadge({ source }: { source: DataSource }) {
  return <Badge variant={SOURCE_STYLE[source] as any} title={source === 'measured' ? 'Measured on the live Mininet/FRR network' : source === 'analytic' ? 'Analytic model (formula), not a measurement' : 'ns-3 discrete-event simulation'}>{source}</Badge>
}

export function OriginBadge({ origin, note }: { origin: Origin; note?: string }) {
  return origin === 'backend'
    ? <Badge variant="success" title="Served by /api/opnet/v1">contract: backend</Badge>
    : <Badge variant="warning" title={note || 'built-in mock of the /api/opnet/v1 contract'}>contract: mock</Badge>
}

export const fmtNum = (v: number | null | undefined, digits = 4) => {
  if (v == null || !Number.isFinite(v)) return '—'
  const a = Math.abs(v)
  if (a !== 0 && (a >= 1e6 || a < 1e-3)) return v.toExponential(2)
  return Number(v.toPrecision(digits)).toString()
}

export const linkLabel = (id: string, l: { a: { dev: string }; b: { dev: string } }) => `${id}: ${l.a.dev} ↔ ${l.b.dev}`

export function Empty({ children }: { children: React.ReactNode }) {
  return <p className="p-3 text-xs text-muted-foreground">{children}</p>
}
