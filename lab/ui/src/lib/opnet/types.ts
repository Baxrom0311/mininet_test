/**
 * OPNET workflow layer - client-side types and the versioned API contract (v1).
 * Contract is documented in docs/opnet-study/port-ui.md. The UI never hard-depends on it:
 * see client.ts for the fallback rules.
 */
import type { DeviceType, Project } from '../types'

export const OPNET_CONTRACT_VERSION = 1
export const OPNET_API = '/api/opnet/v1'

export type StatScope = 'global' | 'node' | 'link' | 'flow'
export type StatKind = 'vector' | 'scalar' | 'both'
/** where the number comes from. Never 'random'. */
export type DataSource = 'measured' | 'analytic' | 'simulated'
/** available = the UI can derive it from stored run results today; planned = needs the backend registry */
export type StatAvailability = 'available' | 'planned'

export type CaptureMode = 'all' | 'sample' | 'bucket' | 'glitch'
export type BucketMode = 'max' | 'min' | 'sum' | 'count' | 'mean' | 'time_avg' | 'sum_per_time' | 'summary'
export interface SampleEvery { kind: 'seconds' | 'values' | 'total'; n: number }
export interface CollectionMode { capture: CaptureMode; bucket?: BucketMode; every?: SampleEvery; reset?: boolean }

export interface StatDef {
  /** "<Group>.<Name>" (OPNET naming); unit is separate */
  id: string
  group: string
  name: string
  unit: string
  scope: StatScope
  kind: StatKind
  availability: StatAvailability
  default_mode: CollectionMode
  description?: string
}
export interface StatGroup { group: string; stats: StatDef[] }
/** GET /api/opnet/v1/statistics */
export interface StatRegistry { version: number; groups: StatGroup[] }

/** one enabled statistic (an OPNET "probe"). object '*' = every object of that scope */
export interface Probe { stat: string; object: string; mode: CollectionMode }

export type AttrKind = 'device' | 'link'
export interface AttrMeta { promoted?: boolean; hidden?: boolean; default?: unknown }

export interface FailureItem { target: string; fail_at: number; recover_after: number | null }
/** target is "link:<id>" or "node:<name>" */
export interface FailureSchedule { name: string; items: FailureItem[] }

export interface AppDefinition {
  name: string
  kind: 'http' | 'ftp' | 'voip' | 'video' | 'tcp' | 'udp' | 'custom'
  /** "NetLab mapping" parameters (scenario app fields) */
  params: { page?: string; think?: number; file?: string; direction?: 'download' | 'upload'; codec?: 'g711' | 'g729'; preset?: string; rate?: string; bytes?: number; size?: number; dscp?: number }
  /** custom application: ordered task names */
  tasks?: string[]
  note?: string
}
export type OperationMode = 'simultaneous' | 'serial_ordered' | 'serial_random'
export interface ProfileApp { app: string; start_offset: number; duration: number | null }
export interface TrafficProfile {
  name: string
  start: number
  duration: number | null
  repetitions: number
  inter_repetition: number
  mode: OperationMode
  apps: ProfileApp[]
}
export interface TaskPhase { name: string; kind: 'request_response' | 'send' | 'think'; bytes: number; think_s: number }
export interface TaskDef { name: string; phases: TaskPhase[] }
export interface Deployment { profile: string; clients: string[]; servers: string[] }

export interface OpnetMeta {
  version: 1
  /** per scenario: enabled statistics */
  probes: Record<string, Probe[]>
  /** per object kind: attribute meta by key */
  attrs: Record<AttrKind, Record<string, AttrMeta>>
  schedules: Record<string, FailureSchedule>
  applications: Record<string, AppDefinition>
  profiles: Record<string, TrafficProfile>
  tasks: Record<string, TaskDef>
  deployments: Record<string, Deployment>
  /** active link model in the object palette */
  link_model?: string
}

export type OpnetProject = Project & { opnet?: OpnetMeta }

export interface ScenarioRow {
  name: string
  duration: number
  apps: number
  events: number
  probes: number
  results: number
  last_run?: string
  last_status?: string
  last_engine?: string
}

export interface DiffEntry { path: string; kind: 'added' | 'removed' | 'changed'; a?: unknown; b?: unknown }

export interface VectorSeries { stat: string; object: string; unit: string; points: { t: number; v: number }[]; source: DataSource; derived?: string }
export interface ScalarRow { stat: string; object: string; unit: string; n: number; min: number; max: number; mean: number; std: number; last: number; source: DataSource; scope: StatScope }

export interface PaletteNodeModel { id: string; vendor: string; label: string; category: string; type: DeviceType; config?: Record<string, unknown>; note: string }
export interface PaletteLinkModel { id: string; label: string; category: string; bw: number; delay: string; note: string }
