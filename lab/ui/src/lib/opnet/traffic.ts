/**
 * Application Config / Profile Config / Task Config + deployment (OPNET doc 03 sec 4.1).
 * OPNET's stochastic application models are NOT reproduced; each application definition is a mapping onto a
 * NetLab scenario app (http/ftp/voip/video/tcp/udp). The deployment step expands profile x clients x servers
 * into ordinary `scenario.apps`, which the three engines already run. Mapping parameters are NetLab choices
 * (labelled in the UI), not OPNET distributions.
 */
import type { Project, ScenarioApp } from '../types'
import { ensureMeta } from './model.js'
import type { AppDefinition, Deployment, TaskDef, TrafficProfile } from './types.js'

/** Preset rows mirror the OPNET preset names; the params are NetLab mappings. */
export const APP_PRESETS: AppDefinition[] = [
  { name: 'Web Browsing (Heavy HTTP1.1)', kind: 'http', params: { page: '500KB', think: 5 }, note: 'NetLab http app: 500 KB page every 5 s' },
  { name: 'Web Browsing (Light HTTP1.1)', kind: 'http', params: { page: '50KB', think: 30 }, note: 'NetLab http app: 50 KB page every 30 s' },
  { name: 'Email (Heavy)', kind: 'tcp', params: { bytes: 2_000_000 }, note: 'Bulk TCP transfer of 2 MB (mapping, not SMTP)' },
  { name: 'Email (Light)', kind: 'tcp', params: { bytes: 100_000 }, note: 'Bulk TCP transfer of 100 KB (mapping, not SMTP)' },
  { name: 'File Transfer (Heavy)', kind: 'ftp', params: { file: '10MB', direction: 'download' } },
  { name: 'File Transfer (Light)', kind: 'ftp', params: { file: '500KB', direction: 'download' } },
  { name: 'Voice over IP Call (PCM Quality)', kind: 'voip', params: { codec: 'g711', dscp: 46 }, note: 'G.711, 64 kbit/s' },
  { name: 'Voice over IP Call (GSM Quality)', kind: 'voip', params: { codec: 'g729', dscp: 46 }, note: 'G.729 8 kbit/s used as the low-rate codec (GSM codec is not modelled)' },
  { name: 'Video Conferencing (Heavy)', kind: 'video', params: { preset: '1080p' } },
  { name: 'Video Conferencing (Light)', kind: 'video', params: { preset: '480p' } },
  { name: 'Telnet Session (Light)', kind: 'tcp', params: { rate: '64kbps' }, note: 'Low-rate TCP stream (mapping)' },
  { name: 'Database Access (Heavy)', kind: 'tcp', params: { bytes: 5_000_000 }, note: 'Bulk TCP (mapping)' },
]

export const DEFAULT_PROFILE = (name: string): TrafficProfile => ({ name, start: 0, duration: null, repetitions: 1, inter_repetition: 0, mode: 'simultaneous', apps: [] })
export const DEFAULT_TASK = (name: string): TaskDef => ({ name, phases: [{ name: 'request', kind: 'request_response', bytes: 10_000, think_s: 1 }] })

export function seedPresets(p: Project) {
  const m = ensureMeta(p)
  for (const a of APP_PRESETS) if (!m.applications[a.name]) m.applications[a.name] = JSON.parse(JSON.stringify(a))
}

/** A custom application (tasks -> phases) maps to a single tcp bulk app whose size is the sum of its phase bytes. */
export function customToDefinition(name: string, tasks: TaskDef[]): AppDefinition {
  const bytes = tasks.flatMap((t) => t.phases).reduce((a, ph) => a + (ph.kind === 'think' ? 0 : ph.bytes), 0)
  return { name, kind: 'custom', params: { bytes: Math.max(bytes, 1) }, tasks: tasks.map((t) => t.name), note: 'Custom application: tasks -> phases collapsed to one TCP transfer of the summed bytes (think phases only space repetitions)' }
}

/** deterministic shuffle (mulberry32 seeded by the profile name): NOT random.*, reproducible */
function seeded(name: string) {
  let h = 1779033703 ^ name.length
  for (let i = 0; i < name.length; i++) { h = Math.imul(h ^ name.charCodeAt(i), 3432918353); h = (h << 13) | (h >>> 19) }
  let s = h >>> 0
  return () => { s = (s + 0x6d2b79f5) >>> 0; let t = s; t = Math.imul(t ^ (t >>> 15), t | 1); t ^= t + Math.imul(t ^ (t >>> 7), t | 61); return ((t ^ (t >>> 14)) >>> 0) / 4294967296 }
}

export function appToScenarioApp(def: AppDefinition, id: string, src: string, dst: string, start: number, stop: number): ScenarioApp {
  const base = { id, src, dst, start: round(start), stop: round(stop), label: def.name }
  const t = def.params
  switch (def.kind) {
    case 'http': return { ...base, type: 'http', page: t.page, think: t.think }
    case 'ftp': return { ...base, type: 'ftp', file: t.file, direction: t.direction || 'download' }
    case 'voip': return { ...base, type: 'voip', codec: t.codec || 'g711', ...(t.dscp != null ? { dscp: t.dscp } : {}) }
    case 'video': return { ...base, type: 'video', preset: t.preset || '720p' }
    case 'udp': return { ...base, type: 'udp', rate: t.rate || '1Mbps', ...(t.size ? { size: t.size } : {}) }
    case 'custom':
    case 'tcp':
    default: return { ...base, type: 'tcp', ...(t.rate ? { rate: t.rate } : {}), ...(t.bytes ? { bytes: t.bytes } : {}) }
  }
}
const round = (x: number) => Math.round(x * 1000) / 1000
const safe = (s: string) => s.replace(/[^A-Za-z0-9]+/g, '').slice(0, 10) || 'x'

/** Expand a deployment into scenario apps (profile start/duration/repetition/operation mode honoured). */
export function expandDeployment(p: Project, defs: Record<string, AppDefinition>, prof: TrafficProfile, dep: Deployment, scenarioDuration: number, idPrefix = ''): ScenarioApp[] {
  const out: ScenarioApp[] = []
  const profEnd = prof.duration == null ? scenarioDuration : Math.min(scenarioDuration, prof.start + prof.duration)
  const rng = seeded(prof.name)
  const clients = dep.clients.filter((c) => p.devices[c])
  const servers = dep.servers.filter((s) => p.devices[s])
  if (!servers.length) return out
  const order = (): typeof prof.apps => {
    if (prof.mode === 'serial_random') {
      const a = [...prof.apps]
      for (let i = a.length - 1; i > 0; i--) { const j = Math.floor(rng() * (i + 1)); [a[i], a[j]] = [a[j], a[i]] }
      return a
    }
    return prof.apps
  }
  clients.forEach((client, ci) => {
    const server = servers[ci % servers.length] // "Destination Preferences": round-robin over supported servers
    if (server === client) return
    let repStart = prof.start
    for (let r = 0; r < Math.max(1, prof.repetitions); r++) {
      let cursor = repStart
      let repEnd = repStart
      order().forEach((pa, ai) => {
        const def = defs[pa.app]
        if (!def) return
        const dur = pa.duration ?? Math.max(1, profEnd - repStart - pa.start_offset)
        const start = prof.mode === 'simultaneous' ? repStart + pa.start_offset : cursor + pa.start_offset
        const stop = Math.min(start + dur, profEnd)
        if (start >= profEnd || stop <= start) return
        cursor = prof.mode === 'simultaneous' ? cursor : stop
        repEnd = Math.max(repEnd, stop)
        out.push(appToScenarioApp(def, `${idPrefix}${safe(prof.name)}_${safe(client)}_${ai}_${r}`, client, server, start, stop))
      })
      repStart = repEnd + prof.inter_repetition
      if (repStart >= profEnd) break
    }
  })
  return out
}

/** Replace apps generated by a previous deployment of the same profile (ids start with "<profile>_"), then add the new ones. */
export function deployProfile(p: Project, scenario: string, profName: string): number {
  const m = ensureMeta(p)
  const prof = m.profiles[profName], dep = m.deployments[profName], sc = p.scenarios[scenario]
  if (!prof || !dep || !sc) return 0
  const prefix = `${safe(prof.name)}_`
  const gen = expandDeployment(p, m.applications, prof, dep, sc.duration)
  sc.apps = sc.apps.filter((a) => !(typeof a.id === 'string' && a.id.startsWith(prefix) && a.label && m.applications[a.label]))
  const taken = new Set(sc.apps.map((a) => a.id))
  let n = 0
  for (const a of gen) if (!taken.has(a.id)) { sc.apps.push(a); n++ }
  return n
}
