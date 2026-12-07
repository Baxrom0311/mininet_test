/**
 * Attribute editor semantics (OPNET doc 03 sec 3.2):
 *  - an attribute value is either EXPLICIT (stored on the object), or inherited from the per-kind
 *    DEFAULT (project.opnet.attrs[kind][key].default), or the BUILT-IN default of the model;
 *  - an attribute can be PROMOTED (pinned at the top / shown in summary) or HIDDEN.
 */
import type { DeviceType, Project } from '../types'
import { ensureMeta, metaOf } from './model.js'
import { linkModelById, linkParamsOf } from './palette.js'
import type { AttrKind } from './types.js'

export interface AttrDef {
  key: string
  kind: AttrKind
  label: string
  type: 'number' | 'string' | 'bool' | 'enum'
  /** dotted path inside the object (device: config.x, link: params.x / up) */
  path: string
  builtin: unknown
  unit?: string
  options?: string[]
  /** device types the attribute applies to (devices only) */
  types?: DeviceType[]
  group: string
}

const L3: DeviceType[] = ['host', 'laptop', 'workstation', 'tablet', 'server', 'iot', 'ipphone', 'smartphone', 'router']

export const ATTRS: AttrDef[] = [
  { key: 'opnet_model', kind: 'device', label: 'model', type: 'string', path: 'config.opnet_model', builtin: '', group: 'General' },
  { key: 'ip_forward', kind: 'device', label: 'IP forwarding', type: 'bool', path: 'config.ip_forward', builtin: false, types: L3, group: 'IP' },
  { key: 'gateway', kind: 'device', label: 'Default gateway', type: 'string', path: 'config.gateway', builtin: '', types: L3.filter((t) => t !== 'router'), group: 'IP' },
  { key: 'stp', kind: 'device', label: 'Spanning tree', type: 'bool', path: 'config.stp', builtin: false, types: ['switch', 'p4switch'], group: 'Switching' },
  { key: 'igmp_snooping', kind: 'device', label: 'IGMP snooping', type: 'bool', path: 'config.igmp_snooping', builtin: false, types: ['switch'], group: 'Switching' },
  { key: 'ssid', kind: 'device', label: 'SSID', type: 'string', path: 'config.ssid', builtin: '', types: ['wifiap'], group: 'Wireless' },
  { key: 'tx_power', kind: 'device', label: 'Tx power', type: 'number', path: 'config.tx_power', builtin: 20, unit: 'dBm', types: ['wifiap'], group: 'Wireless' },
  { key: 'channel', kind: 'device', label: 'Channel (0 = auto)', type: 'number', path: 'config.channel', builtin: 0, types: ['wifiap'], group: 'Wireless' },
  { key: 'bw', kind: 'link', label: 'Data rate', type: 'number', path: 'params.bw', builtin: 100, unit: 'Mbit/s', group: 'Link' },
  { key: 'delay', kind: 'link', label: 'Propagation delay', type: 'string', path: 'params.delay', builtin: '1ms', group: 'Link' },
  { key: 'jitter', kind: 'link', label: 'Jitter', type: 'string', path: 'params.jitter', builtin: '0ms', group: 'Link' },
  { key: 'loss', kind: 'link', label: 'Packet loss', type: 'number', path: 'params.loss', builtin: 0, unit: '%', group: 'Link' },
  { key: 'queue', kind: 'link', label: 'Queue limit', type: 'number', path: 'params.queue', builtin: 1000, unit: 'packets', group: 'Queue' },
  { key: 'qdisc', kind: 'link', label: 'Queue discipline', type: 'enum', path: 'params.qdisc', builtin: 'fifo', options: ['fifo', 'prio', 'fq_codel'], group: 'Queue' },
  { key: 'medium', kind: 'link', label: 'Medium', type: 'enum', path: 'params.medium', builtin: 'wire', options: ['wire', 'wifi'], group: 'Link' },
  { key: 'up', kind: 'link', label: 'condition (enabled)', type: 'bool', path: 'up', builtin: true, group: 'General' },
]

export const attrsFor = (kind: AttrKind, type?: DeviceType) =>
  ATTRS.filter((a) => a.kind === kind && (kind === 'link' || !a.types || (type && a.types.includes(type))))

export function getPath(obj: unknown, path: string): unknown {
  let cur: any = obj
  for (const k of path.split('.')) { if (cur == null) return undefined; cur = cur[k] }
  return cur
}
export function setPath(obj: any, path: string, value: unknown) {
  const ks = path.split('.')
  let cur = obj
  for (const k of ks.slice(0, -1)) { if (cur[k] == null || typeof cur[k] !== 'object') cur[k] = {}; cur = cur[k] }
  if (value === undefined) delete cur[ks[ks.length - 1]]
  else cur[ks[ks.length - 1]] = value
}

export type ValueSource = 'explicit' | 'default' | 'built-in'
export interface Effective { value: unknown; source: ValueSource }

export function objectOf(p: Project, kind: AttrKind, id: string): any {
  return kind === 'device' ? p.devices[id] : p.links[id]
}

/**
 * Effective value of an attribute. For links the model always stores params.*, so a link value equal to the
 * built-in is still "explicit" once present; for devices, absence means inherited.
 */
export function effective(p: Project, def: AttrDef, id: string): Effective {
  const raw = getPath(objectOf(p, def.kind, id), def.path)
  if (raw !== undefined) return { value: raw, source: 'explicit' }
  const meta = metaOf(p).attrs[def.kind][def.key]
  if (meta && meta.default !== undefined) return { value: meta.default, source: 'default' }
  return { value: def.builtin, source: 'built-in' }
}

export const defaultOf = (p: Project, def: AttrDef): unknown => {
  const meta = metaOf(p).attrs[def.kind][def.key]
  return meta && meta.default !== undefined ? meta.default : def.builtin
}

export function setAttr(p: Project, def: AttrDef, ids: string[], value: unknown) {
  for (const id of ids) {
    const o = objectOf(p, def.kind, id)
    if (o) setPath(o, def.path, value)
  }
}

/** "reset to default": write the effective default value onto the object (the model needs a concrete value). */
export function resetToDefault(p: Project, def: AttrDef, ids: string[]) {
  const v = defaultOf(p, def)
  for (const id of ids) {
    const o = objectOf(p, def.kind, id)
    if (!o) continue
    if (def.kind === 'device' && getPath(o, def.path) !== undefined && v === def.builtin && def.builtin === '') setPath(o, def.path, undefined)
    else setPath(o, def.path, v)
  }
}

export function setDefault(p: Project, def: AttrDef, value: unknown | undefined) {
  const m = ensureMeta(p)
  const cur = m.attrs[def.kind][def.key] || {}
  if (value === undefined) delete cur.default
  else cur.default = value
  m.attrs[def.kind][def.key] = cur
}

export function setFlag(p: Project, def: AttrDef, flag: 'promoted' | 'hidden', on: boolean) {
  const m = ensureMeta(p)
  const cur = m.attrs[def.kind][def.key] || {}
  if (on) cur[flag] = true
  else delete cur[flag]
  m.attrs[def.kind][def.key] = cur
}

export const isFlag = (p: Project, def: AttrDef, flag: 'promoted' | 'hidden') => !!metaOf(p).attrs[def.kind][def.key]?.[flag]

/** Select Similar Nodes: ids of devices of the same type */
export const similarDevices = (p: Project, id: string): string[] => {
  const t = p.devices[id]?.type
  return Object.entries(p.devices).filter(([, d]) => d.type === t).map(([k]) => k)
}

/** parse text entered in the editor into the attribute's type; returns undefined when invalid */
export function parseInput(def: AttrDef, raw: string): unknown | undefined {
  if (def.type === 'bool') return raw === 'true'
  if (def.type === 'number') {
    if (raw.trim() === '') return undefined
    const n = Number(raw)
    return Number.isFinite(n) ? n : undefined
  }
  if (def.type === 'enum') return def.options?.includes(raw) ? raw : undefined
  return raw
}

/**
 * Params for a newly drawn link: attribute defaults (Set default), overridden by the active palette link model.
 * Returns {} when nothing is configured, so existing behaviour is unchanged.
 */
export function newLinkDefaults(p: Project, wifiStation = false): Record<string, unknown> {
  const m = metaOf(p)
  const out: Record<string, unknown> = {}
  for (const def of ATTRS) {
    if (def.kind !== 'link' || def.path === 'up') continue
    const d = m.attrs.link[def.key]?.default
    if (d !== undefined) out[def.key] = d
  }
  const lm = linkModelById(m.link_model)
  if (lm && !(wifiStation && lm.id !== 'wifi')) Object.assign(out, linkParamsOf(lm))
  if (wifiStation) delete out.bw // Wi-Fi rate comes from the radio model
  return out
}

/** Apply per-node attribute defaults (Set default) to a freshly created device. */
export function applyDeviceDefaults(p: Project, name: string) {
  const d = p.devices[name]
  if (!d) return
  const m = metaOf(p)
  for (const def of attrsFor('device', d.type)) {
    const v = m.attrs.device[def.key]?.default
    if (v !== undefined && getPath(d, def.path) === undefined) setPath(d, def.path, v)
  }
}
