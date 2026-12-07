/**
 * Contract client for /api/opnet/v1/*. No hard dependency on the backend:
 *   mode 'auto' (default): try the endpoint; if it is missing (404), unreachable or malformed use the built-in mock.
 *   mode 'mock': never call the backend (feature flag; localStorage "netlab.opnet.backend" = "mock", or ?opnet=mock).
 *   mode 'real': call the backend and surface errors (no fallback).
 * Every result reports `origin` so the UI can label mock data honestly.
 */
import { api } from '../api'
import { builtinRegistry, isRegistry } from './registry.js'
import type { Probe, StatRegistry } from './types.js'
import { OPNET_API } from './types.js'

export type Backend = 'auto' | 'mock' | 'real'
export type Origin = 'backend' | 'mock'

export function backendMode(): Backend {
  try {
    const q = new URLSearchParams(location.search).get('opnet')
    if (q === 'mock' || q === 'real' || q === 'auto') return q
    const v = JSON.parse(localStorage.getItem('netlab.opnet.backend') || '"auto"')
    return v === 'mock' || v === 'real' ? v : 'auto'
  } catch {
    return 'auto'
  }
}
export function setBackendMode(mode: Backend) {
  try { localStorage.setItem('netlab.opnet.backend', JSON.stringify(mode)) } catch { /* private mode */ }
}

export async function fetchRegistry(): Promise<{ registry: StatRegistry; origin: Origin; note?: string }> {
  const mode = backendMode()
  if (mode !== 'mock') {
    try {
      const r = await api.get<unknown>(`${OPNET_API}/statistics`)
      if (isRegistry(r)) return { registry: r, origin: 'backend' }
      if (mode === 'real') throw new Error('malformed registry from /api/opnet/v1/statistics')
    } catch (e) {
      if (mode === 'real') throw e
    }
  }
  return {
    registry: builtinRegistry(), origin: 'mock',
    note: mode === 'mock' ? 'mock forced by feature flag' : 'GET /api/opnet/v1/statistics not served; using the built-in registry',
  }
}

/** Best-effort sync of a scenario's probe list to the backend. The project (project.opnet.probes) stays the source of truth. */
export async function pushProbes(project: string, scenario: string, probes: Probe[]): Promise<Origin> {
  if (backendMode() === 'mock') return 'mock'
  try {
    await api.put(`${OPNET_API}/projects/${encodeURIComponent(project)}/scenarios/${encodeURIComponent(scenario)}/probes`, { probes })
    return 'backend'
  } catch {
    return 'mock'
  }
}
