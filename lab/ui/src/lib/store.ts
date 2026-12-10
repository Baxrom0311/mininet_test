/** NetLab holati (zustand). Frontend loyiha modelining asosiy manbai; tarmoq ishlayotganda
 *  har bir o'zgarish backendga ham yuboriladi (qurilma/kabel qo'shish, sozlama, ...). */
import { create } from 'zustand'
import { api, formatApiError } from './api'
import { on } from './bus'
import { storage } from './format'
import { renameScenarioDevice } from './scenario'
import { applyDeviceDefaults, newLinkDefaults } from './opnet/attributes.js'
import { toast } from '@/components/ui/toast'
import type { Device, DeviceType, Info, Link, LinkParams, LinkStats, Project, ScenarioEvent, Selection, Status, ServerRole, ServerServicesConfig } from './types'

export type Mode = 'select' | 'link' | 'delete' | 'place' | 'pick' | 'ping'
export type WinKind = 'device' | 'p4' | 'sdn' | 'scenario' | 'results' | 'telemetry' | 'pdu' | 'security' | 'sdwan' | 'twin' | 'grader' | 'education' | 'routing' | 'ipam' | 'guided_lab' | 'cluster_cli' | 'chaos' | 'isp' | 'internet'
export type ActiveTab = 'canvas' | 'telemetry' | 'security' | 'sdwan' | 'twin' | 'grader' | 'education' | 'results' | 'ipam' | 'chaos' | 'routing' | 'isp' | 'internet' | 'opnet'
export interface Win { id: string; kind: WinKind; ref: string; tab?: string; z: number; x: number; y: number; w: number; h: number; arg?: any }

const TYPE_PREFIX: Record<DeviceType, string> = {
  host: 'pc',
  laptop: 'lap',
  workstation: 'ws',
  tablet: 'tab',
  server: 'srv',
  iot: 'iot',
  ipphone: 'phone',
  smartphone: 'sp',
  switch: 's',
  p4switch: 'p',
  router: 'r',
  sdnrouter: 'sr',
  wifiap: 'ap',
}
export const L3: DeviceType[] = ['host', 'laptop', 'workstation', 'tablet', 'server', 'iot', 'ipphone', 'smartphone', 'router']

export const emptyProject = (name = 'untitled'): Project => ({
  version: 1, name, devices: {}, links: {}, p4_programs: {}, controllers: {}, scenarios: {}, notes: '', meters_per_px: 0.25,
})

interface State {
  info: Info | null
  templates: { p4: Record<string, string>; sdn: Record<string, string> }
  status: Status
  project: Project
  selection: Selection
  dirty: boolean
  stats: Record<string, LinkStats>
  history: Record<string, { t: number; ab: number; ba: number }[]>
  mode: Mode
  placeType: DeviceType | null
  placeRole: ServerRole | null
  linkSrc: string | null
  pingSrc: string | null
  overlay: ScenarioEvent[]
  pickCb: ((x: number, y: number) => void) | null
  busy: string | null
  wsOk: boolean
  wins: Win[]
  zTop: number
  theme: 'dark' | 'light'
  canUndo: boolean
  canRedo: boolean
  activeTab: ActiveTab
  sidebarCollapsed: boolean
  inspectorOpen: boolean
}

export const useStore = create<State>(() => ({
  info: null, templates: { p4: {}, sdn: {} }, status: { running: false }, project: emptyProject(), selection: null, dirty: false,
  stats: {}, history: {}, mode: 'select', placeType: null, placeRole: null, linkSrc: null, pingSrc: null, overlay: [], pickCb: null, busy: null, wsOk: false, wins: [], zTop: 10,
  theme: document.documentElement.classList.contains('dark') ? 'dark' : 'light',
  canUndo: false, canRedo: false,
  activeTab: 'canvas',
  sidebarCollapsed: false,
  inspectorOpen: false,
}))

const S = () => useStore.getState()
const set = useStore.setState
const clone = <T,>(x: T): T => JSON.parse(JSON.stringify(x))

// ---------------- bekor qilish / qaytarish ----------------
// Har mutate() dan oldingi loyiha holati saqlanadi. Tez ketma-ket o'zgarishlar (yozish, 700 ms ichida)
// bitta qadamga birlashtiriladi. Tarmoq ishlayotganda o'chirilgan: backend holati bilan farqlanib qoladi.
const undoStack: Project[] = [], redoStack: Project[] = []
let lastPush = 0
const HISTORY_MAX = 100
const syncFlags = () => set({ canUndo: undoStack.length > 0, canRedo: redoStack.length > 0 })

export function pushHistory(prev: Project, coalesce = true) {
  const now = Date.now()
  if (!(coalesce && now - lastPush < 700 && undoStack.length)) {
    undoStack.push(prev)
    if (undoStack.length > HISTORY_MAX) undoStack.shift()
  }
  lastPush = now
  redoStack.length = 0
  syncFlags()
}

function restore(p: Project) {
  set((s) => ({
    project: p, dirty: true,
    selection: s.selection && (
      s.selection.kind === 'device' ? p.devices[s.selection.id] :
      s.selection.kind === 'link' ? p.links[s.selection.id] :
      s.selection.kind === 'multi' ? s.selection.ids.some((id) => p.devices[id]) : false
    ) ? s.selection : null,
    wins: s.wins.filter((w) => w.kind === 'results' || w.kind === 'telemetry' || w.kind === 'pdu' || w.kind === 'security' || w.kind === 'routing' || w.kind === 'sdwan' || w.kind === 'twin' || w.kind === 'education' || w.kind === 'grader' || w.kind === 'ipam' || (w.kind === 'device' ? p.devices[w.ref] : w.kind === 'p4' ? p.p4_programs[w.ref] != null
      : w.kind === 'sdn' ? p.controllers[w.ref] : p.scenarios?.[w.ref])),
  }))
  storage.set('netlab.draft', p)
}

export function undo() {
  if (running()) return toast("Tarmoq ishlayotganda bekor qilib bo'lmaydi — avval to'xtating", 'warn')
  const prev = undoStack.pop(); if (!prev) return
  redoStack.push(S().project); lastPush = 0
  restore(prev); syncFlags()
}
export function redo() {
  if (running()) return toast("Tarmoq ishlayotganda qaytarib bo'lmaydi — avval to'xtating", 'warn')
  const next = redoStack.pop(); if (!next) return
  undoStack.push(S().project); lastPush = 0
  restore(next); syncFlags()
}
const clearHistory = () => { undoStack.length = 0; redoStack.length = 0; lastPush = 0; syncFlags() }

/** Loyihani o'zgartirish: draft (nusxa) ustida ishlaydi, tarixga yozadi va dirty belgisini qo'yadi. */
export function mutate(fn: (p: Project) => void, opts: { history?: boolean } = {}) {
  const before = S().project
  const p = clone(before)
  fn(p)
  if (opts.history !== false) pushHistory(before)
  set({ project: p, dirty: true })
  storage.set('netlab.draft', p)
  return p
}

export const running = () => !!S().status.running

async function live(fn: () => Promise<unknown>, okMsg?: string, before?: Project) {
  if (!running()) return true
  try { await fn(); if (okMsg) toast(okMsg, 'ok'); return true } catch (e: unknown) {
    toast(formatApiError(e, 'Amal bajarilmadi'), 'error')
    try {
      const state = await api.get<{ project: Project | null; running: boolean }>('/api/net/project')
      if (state.project && state.running) {
        // Keep local scenario/code edits, but restore authoritative network state.
        restore({ ...S().project, devices: state.project.devices, links: state.project.links })
      } else if (before) restore(before)
    } catch { if (before) restore(before); toast('Ulanishni tiklab, sahifani yangilang', 'warn') }
    return false
  }
}

export function loadProject(p: Project, dirty = false) {
  const q = clone(p)
  for (const k of ['devices', 'links', 'p4_programs', 'controllers', 'scenarios'] as const) (q as any)[k] ||= {}
  set({ project: q, selection: null, dirty, wins: [], overlay: [] })
  storage.set('netlab.draft', q)
  clearHistory()
}

export const portsOf = (p: Project, dev: string) => {
  const out: Record<number, { lid: string; peer: string; peerPort: number; side: 'a' | 'b' }> = {}
  for (const [lid, l] of Object.entries(p.links)) {
    if (l.a.dev === dev) out[l.a.port] = { lid, peer: l.b.dev, peerPort: l.b.port, side: 'a' }
    if (l.b.dev === dev) out[l.b.port] = { lid, peer: l.a.dev, peerPort: l.a.port, side: 'b' }
  }
  return out
}
const freePort = (p: Project, dev: string) => { const u = portsOf(p, dev); let i = 1; while (u[i]) i++; return i }
export const ifname = (dev: string, port: number) => `${dev}-eth${port}`
export const devMac = (id: number, port: number) => '00:00:00:' + [(id >> 8) & 255, id & 255, port & 255].map((x) => x.toString(16).padStart(2, '0')).join(':')

export const SERVER_ROLE_PRESETS: { key: ServerRole; label: string; desc: string; icon: string; port: string }[] = [
  { key: 'multi', label: 'Universal Server', desc: "Ko'p xizmatli universal server (HTTP, DNS, DHCP, Syslog, TFTP, AAA)", icon: '🖥️', port: '80, 53, 67, 514' },
  { key: 'web', label: 'Web Server (srv-web)', desc: 'HTTP / HTTPS veb-server (port 80, 443) va HTML veb-saytlar ombori', icon: '🌐', port: '80, 443' },
  { key: 'dns', label: 'DNS Server (srv-dns)', desc: 'Domen nomlari tizimi (port 53) va A / CNAME yozuvlar boshqaruvi', icon: '🔍', port: '53' },
  { key: 'dhcp', label: 'DHCP Server (srv-dhcp)', desc: 'Dinamik IP taqsimlash xizmati (hovuzlar, gateway va DNS opsiyalari)', icon: '📡', port: '67' },
  { key: 'syslog', label: 'Syslog & NTP Server (srv-log)', desc: 'Markazlashtirilgan hodisalar jurnali (514) va vaqt sinxronizatsiyasi (123)', icon: '📋', port: '514, 123' },
  { key: 'tftp', label: 'TFTP Storage Server (srv-tftp)', desc: 'Cisco IOS obrazlari va router/switch konfiguratsiyalari ombori (69)', icon: '📁', port: '69' },
  { key: 'aaa', label: 'AAA / RADIUS Server (srv-aaa)', desc: 'Foydalanuvchilar autentifikatsiyasi va ruxsatlar (RADIUS 1812)', icon: '🔐', port: '1812' },
  { key: 'mail', label: 'Email Server (srv-mail)', desc: 'Korporativ elektron pochta xizmati (SMTP 25, POP3 110)', icon: '✉️', port: '25, 110' },
]

export function serverRoleLabel(role?: string): string {
  const p = SERVER_ROLE_PRESETS.find((x) => x.key === role)
  return p ? p.label : 'Server'
}

export function createDefaultServerServices(role: ServerRole = 'multi'): ServerServicesConfig {
  const isAll = role === 'multi'

  const http = {
    enabled: isAll || role === 'web',
    port: 80,
    https_port: 443,
    files: {
      'index.html': `<!DOCTYPE html>
<html>
<head>
  <meta charset="utf-8">
  <title>NetLab Enterprise Web Server</title>
  <style>
    body { font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif; background: #0f172a; color: #f8fafc; margin: 0; padding: 2rem; }
    .container { max-width: 720px; margin: 0 auto; background: #1e293b; border: 1px solid #334155; border-radius: 12px; padding: 2rem; box-shadow: 0 10px 25px -5px rgba(0,0,0,0.3); }
    h1 { color: #38bdf8; margin-top: 0; font-size: 1.75rem; display: flex; align-items: center; gap: 0.5rem; }
    p { color: #94a3b8; line-height: 1.6; }
    .badge { display: inline-flex; align-items: center; background: #065f46; color: #34d399; font-size: 12px; font-weight: 600; padding: 4px 10px; border-radius: 9999px; }
    .grid { display: grid; grid-template-columns: repeat(2, 1fr); gap: 1rem; margin-top: 1.5rem; }
    .box { background: #0f172a; border: 1px solid #334155; padding: 1rem; border-radius: 8px; }
    .box h4 { margin: 0 0 0.5rem 0; color: #f1f5f9; }
    .box p { margin: 0; font-size: 13px; font-family: monospace; color: #38bdf8; }
  </style>
</head>
<body>
  <div class="container">
    <h1>🌐 NetLab Enterprise Server</h1>
    <p>Welcome to NetLab Enterprise Virtual Cloud Platform. This web server is fully operational and serving HTTP/HTTPS requests.</p>
    <div style="margin: 1rem 0;">
      Status: <span class="badge">● Online & Ready</span>
    </div>
    <div class="grid">
      <div class="box">
        <h4>HTTP Service</h4>
        <p>Port: 80 (TCP)</p>
      </div>
      <div class="box">
        <h4>HTTPS Secure</h4>
        <p>Port: 443 (TLS/SSL)</p>
      </div>
      <div class="box">
        <h4>Document Root</h4>
        <p>/var/www/html/</p>
      </div>
      <div class="box">
        <h4>Access Logging</h4>
        <p>Active (Live)</p>
      </div>
    </div>
  </div>
</body>
</html>`,
      'style.css': `body { background: #0f172a; color: #f8fafc; font-family: system-ui; }\nh1 { color: #38bdf8; }\n.btn { background: #0284c7; color: white; padding: 8px 16px; border-radius: 6px; }`,
      'about.html': `<!DOCTYPE html><html><body style="background:#0f172a;color:#fff;padding:2rem;"><h1>About NetLab Enterprise</h1><p>High fidelity network emulation with Cisco IOS CLI, P4 programmable dataplanes, and SDN controllers.</p></body></html>`
    },
    logs: [
      { timestamp: '12:00:01', method: 'GET', url: '/', status: 200, client_ip: '10.0.1.20' },
      { timestamp: '12:00:02', method: 'GET', url: '/style.css', status: 200, client_ip: '10.0.1.20' }
    ]
  }

  const dns = {
    enabled: isAll || role === 'dns',
    port: 53,
    records: [
      { name: 'web.lab', type: 'A' as const, value: '10.0.1.10' },
      { name: 'dns.lab', type: 'A' as const, value: '10.0.1.10' },
      { name: 'router.lab', type: 'A' as const, value: '10.0.1.1' },
      { name: 'gw.lab', type: 'A' as const, value: '10.0.1.1' },
      { name: 'mail.lab', type: 'A' as const, value: '10.0.1.10' },
      { name: 'log.lab', type: 'A' as const, value: '10.0.1.10' },
      { name: 'tftp.lab', type: 'A' as const, value: '10.0.1.10' },
      { name: 'www.lab', type: 'CNAME' as const, value: 'web.lab' }
    ],
    logs: [
      { timestamp: '12:01:10', domain: 'web.lab', type: 'A', answer: '10.0.1.10', client_ip: '10.0.1.20' },
      { timestamp: '12:02:15', domain: 'router.lab', type: 'A', answer: '10.0.1.1', client_ip: '10.0.1.25' }
    ]
  }

  const dhcp = {
    enabled: isAll || role === 'dhcp',
    pools: [
      {
        iface: '',
        gateway: '10.0.1.1',
        dns: '10.0.1.10',
        start: '10.0.1.100',
        end: '10.0.1.200',
        mask: '255.255.255.0',
        lease: 3600
      }
    ],
    leases: [
      { mac: '00:00:00:01:00:01', ip: '10.0.1.101', hostname: 'pc1', expires: '59 min' },
      { mac: '00:00:00:02:00:01', ip: '10.0.1.102', hostname: 'pc2', expires: '58 min' }
    ]
  }

  const syslog = {
    enabled: isAll || role === 'syslog',
    port: 514,
    events: [
      { timestamp: '12:10:00', severity: 5, facility: 16, source: 'r1', message: '%SYS-5-CONFIG_I: Configured from console by admin on vty0' },
      { timestamp: '12:10:04', severity: 3, facility: 17, source: 'sw1', message: '%LINK-3-UPDOWN: Interface GigabitEthernet0/1, changed state to up' },
      { timestamp: '12:10:15', severity: 5, facility: 16, source: 'r1', message: '%OSPF-5-ADJCHG: Process 1, Nbr 10.0.1.2 on eth1 from LOADING to FULL' },
      { timestamp: '12:11:30', severity: 6, facility: 1, source: 'srv1', message: 'systemd[1]: Started Network Time Synchronization service' },
      { timestamp: '12:12:00', severity: 4, facility: 16, source: 'r1', message: '%SEC-4-LOGIN_FAILED: Login failed for user root from 10.0.1.55' },
      { timestamp: '12:13:20', severity: 6, facility: 16, source: 'sw1', message: '%LINEPROTO-5-UPDOWN: Line protocol on Interface eth1, changed state to up' }
    ]
  }

  const ntp = {
    enabled: isAll || role === 'syslog' || role === 'ntp',
    port: 123,
    stratum: 1,
    clients: ['10.0.1.1 (r1)', '10.0.1.2 (sw1)', '10.0.1.20 (pc1)']
  }

  const tftp = {
    enabled: isAll || role === 'tftp',
    port: 69,
    files: [
      { name: 'c2900-universalk9-mz.SPA.151-4.M4.bin', size: '33.5 MB', type: 'Cisco IOS Image', content: '[Binary Cisco IOS Firmware Image v15.1(4)M4]' },
      { name: 'c3750-ipservicesk9-mz.122-55.SE10.bin', size: '12.2 MB', type: 'Cisco IOS Image', content: '[Binary Cisco Catalyst 3750 Image]' },
      { name: 'router-running-config.cfg', size: '2.4 KB', type: 'Router Config', content: '!\nversion 15.1\nservice timestamps log datetime\nhostname Router1\n!\ninterface GigabitEthernet0/0\n ip address 10.0.1.1 255.255.255.0\n no shutdown\n!\nrouter ospf 1\n network 10.0.1.0 0.0.0.255 area 0\n!\nend\n' },
      { name: 'switch-vlan-database.dat', size: '1.1 KB', type: 'Router Config', content: 'VLAN 1: default\nVLAN 10: Management\nVLAN 20: Engineering\nVLAN 30: Guest\n' },
      { name: 'enterprise-banner-motd.txt', size: '240 B', type: 'Text File', content: '*************************************************\n* WARNING: UNAUTHORIZED ACCESS IS PROHIBITED!   *\n* All activities are monitored and logged.      *\n*************************************************\n' }
    ]
  }

  const aaa = {
    enabled: isAll || role === 'aaa',
    port: 1812,
    secret: 'cisco123',
    nas_clients: [
      { ip: '10.0.1.1', secret: 'cisco123' },
      { ip: '10.0.1.2', secret: 'cisco123' }
    ],
    users: [
      { username: 'admin', password: 'Cisco123!', privilege: 15 },
      { username: 'operator', password: 'Operator123!', privilege: 7 },
      { username: 'guest', password: 'Guest123!', privilege: 1 }
    ]
  }

  const mail = {
    enabled: isAll || role === 'mail',
    domain: 'lab.net',
    users: ['admin@lab.net', 'alice@lab.net', 'bob@lab.net', 'student@lab.net'],
    inbox: [
      { id: 'm1', from: 'admin@lab.net', to: 'alice@lab.net', subject: 'Xush kelibsiz — NetLab korporativ pochtasi', body: 'Salom Alice! NetLab serverida sizning pochtangiz muvaffaqiyatli faollashtirildi.', date: '10:05' },
      { id: 'm2', from: 'noc@lab.net', to: 'admin@lab.net', subject: 'Router R1 link UP hodisasi', body: "eth1 interfeysi faollashdi va OSPF qo'shnichilik to'liq o'rnatildi.", date: '10:12' }
    ]
  }

  return { role, http, dns, dhcp, syslog, ntp, tftp, aaa, mail }
}

export function applyServerRolePreset(config: Record<string, any>, role: ServerRole): Record<string, any> {
  const newServices = createDefaultServerServices(role)
  if (config.services?.http?.files) newServices.http!.files = { ...config.services.http.files }
  if (config.services?.dns?.records) newServices.dns!.records = [...config.services.dns.records]
  if (config.services?.tftp?.files) newServices.tftp!.files = [...config.services.tftp.files]
  if (config.services?.aaa?.users) newServices.aaa!.users = [...config.services.aaa.users]
  config.role = role
  config.services = newServices
  if (newServices.dhcp?.pools?.length) {
    config.dhcp_server = { pools: newServices.dhcp.pools }
  }
  return config
}

export async function setServerPreset(name: string, role: ServerRole) {
  const before = S().project
  const p = mutate((p) => {
    const d = p.devices[name]
    if (d) {
      d.config = applyServerRolePreset(d.config || {}, role)
    }
  })
  toast(`${name}: ${serverRoleLabel(role)} roli qo'llandi`, 'ok')
  return live(async () => {
    try {
      await api.post(`/api/device/${name}/services/preset`, { preset: role, role })
    } catch {
      await api.put(`/api/net/device/${name}/config`, { project: p })
    }
  }, undefined, before)
}

function defaultConfig(p: Project, type: DeviceType, rolePreset?: ServerRole): Record<string, any> {
  switch (type) {
    case 'server': {
      const role = rolePreset || 'multi'
      const services = createDefaultServerServices(role)
      return {
        interfaces: {},
        gateway: '',
        routes: [],
        role,
        services,
        dhcp_server: services.dhcp ? { pools: services.dhcp.pools } : undefined,
      }
    }
    case 'host':
    case 'laptop':
    case 'workstation':
    case 'tablet':
    case 'iot':
    case 'ipphone':
    case 'smartphone':
      return { interfaces: {}, gateway: '', routes: [] }
    case 'switch': return { mode: 'standalone', stp: false, controller: '' }
    case 'p4switch': return { program: Object.keys(p.p4_programs)[0] || '', runtime: '' }
    case 'router': return { interfaces: {}, daemons: ['ospfd'], startup: '', routes: [] }
    case 'sdnrouter': return { interfaces: {}, controller: Object.keys(p.controllers)[0] || '', routes: [] }
    case 'wifiap': return { standard: '80211ax', band: 5, width: 20, tx_power: 20, ssid: '', channel: 0 }
  }
}

// ---------------- qurilmalar ----------------
export async function addDevice(type: DeviceType, x: number, y: number, rolePreset?: ServerRole) {
  const before = S().project
  let name = ''
  const p = mutate((p) => {
    if (type === 'p4switch' && !Object.keys(p.p4_programs).length && S().templates.p4.l2_switch) p.p4_programs.l2_switch = S().templates.p4.l2_switch
    if (type === 'sdnrouter' && !Object.keys(p.controllers).length && S().templates.sdn.l3_router) p.controllers.c1 = { code: S().templates.sdn.l3_router, port: 6653 }
    const role = type === 'server' ? (rolePreset || S().placeRole || 'multi') : undefined
    const pre = TYPE_PREFIX[type]
    let i = 1; while (p.devices[pre + i]) i++
    name = pre + i
    const id = Object.values(p.devices).reduce((m, d) => Math.max(m, d.id || 0), 0) + 1
    p.devices[name] = { id, type, x: Math.round(x), y: Math.round(y), config: defaultConfig(p, type, role) }
    applyDeviceDefaults(p, name) // OPNET attribute defaults (project.opnet), no-op when none are set
  })
  set({ selection: { kind: 'device', id: name } })
  if (!await live(() => api.post('/api/net/device/' + name, { project: p }), undefined, before)) return null
  return name
}

export async function removeDevice(name: string) {
  const before = S().project
  mutate((p) => {
    for (const x of Object.values(portsOf(p, name))) delete p.links[x.lid]
    delete p.devices[name]
  })
  set((s) => {
    let nextSel = s.selection
    if (s.selection?.kind === 'device' && s.selection.id === name) {
      nextSel = null
    } else if (s.selection?.kind === 'multi') {
      const remaining = s.selection.ids.filter((id) => id !== name)
      nextSel = remaining.length > 1 ? { kind: 'multi', ids: remaining } : remaining.length === 1 ? { kind: 'device', id: remaining[0] } : null
    }
    return {
      selection: nextSel,
      wins: s.wins.filter((w) => !(w.kind === 'device' && w.ref === name)),
    }
  })
  await live(() => api.del('/api/net/device/' + name), undefined, before)
}

export async function removeDevices(names: string[]) {
  const before = S().project
  const nameSet = new Set(names)
  mutate((p) => {
    for (const name of names) {
      for (const x of Object.values(portsOf(p, name))) delete p.links[x.lid]
      delete p.devices[name]
    }
  })
  set((s) => ({
    selection: null,
    wins: s.wins.filter((w) => !(w.kind === 'device' && nameSet.has(w.ref))),
  }))
  for (const name of names) {
    await live(() => api.del('/api/net/device/' + name), undefined, before)
  }
}

export function renameDevice(oldName: string, newName: string) {
  if (running()) { toast("Tarmoq ishlayotganda nom o'zgarmaydi — avval to'xtating", 'error'); return false }
  if (!/^[a-z][a-z0-9]{0,7}$/.test(newName)) { toast('Nom: kichik lotin harf bilan, 1-8 belgi [a-z0-9]', 'error'); return false }
  if (S().project.devices[newName]) { toast('Bu nom band', 'error'); return false }
  mutate((p) => {
    const d = p.devices[oldName]
    if (d.config?.interfaces) {
      const n: Record<string, any> = {}
      for (const [k, v] of Object.entries(d.config.interfaces)) n[k.replace(oldName + '-', newName + '-')] = v
      d.config.interfaces = n
    }
    p.devices[newName] = d; delete p.devices[oldName]
    for (const l of Object.values(p.links)) { if (l.a.dev === oldName) l.a.dev = newName; if (l.b.dev === oldName) l.b.dev = newName }
    for (const sc of Object.values(p.scenarios || {})) {
      renameScenarioDevice(sc, oldName, newName)
    }
  })
  set((s) => ({ selection: { kind: 'device', id: newName }, wins: s.wins.map((w) => w.kind === 'device' && w.ref === oldName ? { ...w, ref: newName, id: 'dev:' + newName } : w) }))
  return true
}

export function moveDevice(name: string, x: number, y: number, persist = false) {
  const p = S().project
  const d = p.devices[name]; if (!d) return
  const np = { ...p, devices: { ...p.devices, [name]: { ...d, x, y } } }
  set({ project: np, dirty: persist ? true : S().dirty })
  if (persist) storage.set('netlab.draft', np)
}

export function moveDevices(deltas: Record<string, { x: number; y: number }>, persist = false) {
  const p = S().project
  const nextDevices = { ...p.devices }
  let changed = false
  for (const [name, pos] of Object.entries(deltas)) {
    const d = p.devices[name]
    if (d && (d.x !== pos.x || d.y !== pos.y)) {
      nextDevices[name] = { ...d, x: pos.x, y: pos.y }
      changed = true
    }
  }
  if (!changed) return
  const np = { ...p, devices: nextDevices }
  set({ project: np, dirty: persist ? true : S().dirty })
  if (persist) storage.set('netlab.draft', np)
}

export async function saveDeviceConfig(name: string, cfg: Record<string, any>) {
  const before = S().project
  const p = mutate((p) => { p.devices[name].config = cfg })
  return live(() => api.put(`/api/net/device/${name}/config`, { project: p }), running() ? `${name}: qo'llandi` : undefined, before)
}

// ---------------- kabellar ----------------
export async function addLink(a: string, b: string) {
  const before = S().project
  if (a === b) return null
  let lid = ''
  const p = mutate((p) => {
    let i = 1; while (p.links['l' + i]) i++
    lid = 'l' + i
    const ta = p.devices[a].type, tb = p.devices[b].type
    const sta = ta === 'wifiap' && L3.includes(tb) ? b : tb === 'wifiap' && L3.includes(ta) ? a : null
    const hasWifi = sta && Object.values(p.links).some((x) => x.params?.medium === 'wifi' && (x.a.dev === sta || x.b.dev === sta))
    const params: LinkParams = { bw: 100, delay: '1ms', jitter: '0ms', loss: 0, queue: 1000, medium: sta && !hasWifi ? 'wifi' : 'wire', ...newLinkDefaults(p, !!sta && !hasWifi) }
    p.links[lid] = { a: { dev: a, port: freePort(p, a) }, b: { dev: b, port: freePort(p, b) }, params, up: true }
  })
  set({ selection: { kind: 'link', id: lid } })
  if (!await live(() => api.post('/api/net/link/' + lid, { project: p }), undefined, before)) return null
  return lid
}

export async function removeLink(lid: string) {
  const before = S().project
  if (!S().project.links[lid]) return
  mutate((p) => {
    const l = p.links[lid]
    for (const side of ['a', 'b'] as const) {
      const ifs = p.devices[l[side].dev]?.config?.interfaces
      if (ifs) delete ifs[ifname(l[side].dev, l[side].port)]
    }
    delete p.links[lid]
  })
  set((s) => ({ selection: s.selection?.kind === 'link' && s.selection.id === lid ? null : s.selection }))
  await live(() => api.del('/api/net/link/' + lid), undefined, before)
}

export async function updateLink(lid: string, params?: Partial<LinkParams> | null, up?: boolean) {
  const before = S().project
  const p = mutate((p) => {
    const l = p.links[lid]
    if (params) l.params = { ...l.params, ...params }
    if (up !== undefined) l.up = up
  })
  return live(() => api.patch('/api/net/link/' + lid, { params: params ? p.links[lid].params : undefined, up }), undefined, before)
}

// ---------------- tarmoq / saqlash ----------------
export async function startNet() {
  let v: { errors: string[] }
  try { v = await api.post<{ errors: string[] }>('/api/validate', S().project) }
  catch (e: unknown) { toast(formatApiError(e, 'Tekshiruvda xatolik'), 'error'); return }
  if (v.errors.length) { toast('Loyiha xatolari:\n• ' + v.errors.slice(0, 6).join('\n• '), 'error'); return }
  set({ busy: 'Tarmoq ishga tushirilmoqda...' })
  try { set({ status: await api.post('/api/net/start', { project: S().project }) }); toast('Tarmoq ishga tushdi', 'ok') }
  catch (e: unknown) { toast(formatApiError(e, 'Tarmoq ishga tushmadi'), 'error') } finally { set({ busy: null }) }
}
export async function stopNet() {
  set({ busy: "To'xtatilmoqda..." })
  try { set({ status: await api.post('/api/net/stop') }) } catch (e: unknown) { toast(formatApiError(e, "To'xtatishda xatolik"), 'error') } finally { set({ busy: null, stats: {} }) }
}
export async function saveProject(name?: string) {
  const n = name || S().project.name
  const p = mutate((p) => { p.name = n }, { history: false })
  const r = await api.put<{ warnings: string[] }>('/api/projects/' + encodeURIComponent(n), p)
  set({ dirty: false })
  toast(`Saqlandi: ${n}` + (r.warnings?.length ? `\n(${r.warnings.length} ogohlantirish)` : ''), 'ok')
}

// ---------------- kanvas rejimi / oynalar ----------------
export const setMode = (mode: Mode, placeType: DeviceType | null = null, placeRole: ServerRole | null = null) => set({ mode, placeType, placeRole: mode === 'place' ? placeRole : null, linkSrc: null, pingSrc: null, ...(mode !== 'pick' ? { pickCb: null } : {}) })
export const setPingSrc = (pingSrc: string | null) => set({ pingSrc })
export const pickPoint = (cb: (x: number, y: number) => void) => set({ mode: 'pick', pickCb: cb })
export const setActiveTab = (activeTab: ActiveTab) => set({ activeTab })
export const toggleSidebar = () => set((s) => ({ sidebarCollapsed: !s.sidebarCollapsed }))
export const setSidebarCollapsed = (sidebarCollapsed: boolean) => set({ sidebarCollapsed })
export const toggleInspector = () => set((s) => ({ inspectorOpen: !s.inspectorOpen }))
export const setInspectorOpen = (inspectorOpen: boolean) => set({ inspectorOpen })
export const select = (selection: Selection) => set({ selection, inspectorOpen: !!selection })

export function openWin(kind: WinKind, ref: string, opts: { tab?: string; w?: number; h?: number; arg?: any } = {}) {
  const id = `${kind}:${ref}`
  const s = S()
  const ex = s.wins.find((w) => w.id === id)
  const arg = opts.arg && kind === 'results' ? { ...opts.arg, project: s.project.name } : opts.arg
  const z = s.zTop + 1
  if (ex) { set({ zTop: z, wins: s.wins.map((w) => w.id === id ? { ...w, z, tab: opts.tab || w.tab, arg: arg ?? w.arg } : w) }); return }
  const off = (s.wins.length * 28) % 200
  const w: Win = { id, kind, ref, tab: opts.tab, z, x: Math.min(innerWidth - 480, 290 + off), y: Math.min(innerHeight - 340, 80 + off), w: opts.w || 760, h: opts.h || 540, arg }
  set({ zTop: z, wins: [...s.wins, w] })
}
export const closeWin = (id: string) => set((s) => ({ wins: s.wins.filter((w) => w.id !== id) }))
export const focusWin = (id: string) => set((s) => { const z = s.zTop + 1; return { zTop: z, wins: s.wins.map((w) => w.id === id ? { ...w, z } : w) } })
export const updateWin = (id: string, patch: Partial<Win>) => set((s) => ({ wins: s.wins.map((w) => w.id === id ? { ...w, ...patch } : w) }))

// ---------------- backend hodisalari ----------------
on('ev:state', (st: Status) => set({ status: st }))
on('ws', (ok: boolean) => set({ wsOk: ok }))
on('ev:stats', (ev: { links: Record<string, LinkStats> }) => {
  const now = Date.now()
  const s = S()
  const stats = { ...s.stats }, history = { ...s.history }
  for (const [lid, st] of Object.entries(ev.links || {})) {
    stats[lid] = st
    const h = (history[lid] || []).concat({ t: now, ab: st.ab_bps, ba: st.ba_bps })
    history[lid] = h.length > 60 ? h.slice(-60) : h
  }
  set({ stats, history })
})
on('ev:link', (ev: { link: string; up: boolean; params?: LinkParams }) => {
  const l = S().project.links[ev.link]
  if (!l) return
  const nl: Link = { ...l, up: ev.up, params: ev.params || l.params }
  set({ project: { ...S().project, links: { ...S().project.links, [ev.link]: nl } } })
})

export function toggleTheme() {
  const dark = S().theme !== 'dark'
  document.documentElement.classList.toggle('dark', dark)
  storage.set('netlab.theme', dark ? 'dark' : 'light')
  set({ theme: dark ? 'dark' : 'light' })      // grafiklar CSS ranglarini qayta o'qiydi
}

export const devLabel = (t: string) => {
  const lbl = S().info?.device_types[t]?.label
  if (lbl) return lbl
  if (t === 'tablet') return 'Planshet'
  if (t === 'iot') return 'IoT Qurilma / Kamera'
  return t
}
export type { Device }
