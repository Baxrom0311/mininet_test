import { useEffect, useRef, useState } from 'react'
import {
  Cable,
  ChevronDown,
  ChevronLeft,
  ChevronRight,
  Cpu,
  LineChart,
  MousePointer2,
  Network,
  Plus,
  Radio,
  Trash2,
} from 'lucide-react'
import { DeviceIcon } from '@/components/DeviceIcon'
import { Button } from '@/components/ui/button'
import { Dialog } from '@/components/ui/dialog'
import { Field, Input } from '@/components/ui/input'
import { Select } from '@/components/ui/select'
import { Tip } from '@/components/ui/tooltip'
import { toast } from '@/components/ui/toast'
import { mutate, openWin, serverRoleLabel, setMode, toggleSidebar, useStore } from '@/lib/store'
import type { ControllerType, DeviceType, ServerRole } from '@/lib/types'
import { cn } from '@/lib/utils'

export const SERVER_ROLE_ITEMS: { role: ServerRole; label: string; tag: string; icon: string; desc: string }[] = [
  { role: 'multi', label: 'Server (Universal)', tag: 'srv', icon: '🖥️', desc: "Ko'p xizmatli universal server" },
  { role: 'web', label: 'Web Server', tag: 'srv-web', icon: '🌐', desc: 'HTTP / HTTPS veb-saytlar ombori' },
  { role: 'dns', label: 'DNS Server', tag: 'srv-dns', icon: '🔍', desc: 'Domen nomlari tizimi (resolver)' },
  { role: 'dhcp', label: 'DHCP Server', tag: 'srv-dhcp', icon: '📡', desc: 'Dinamik IP taqsimlash xizmati' },
  { role: 'syslog', label: 'Syslog & NTP Server', tag: 'srv-log', icon: '📋', desc: 'Markaziy loglar va NTP vaqt' },
  { role: 'tftp', label: 'TFTP Storage Server', tag: 'srv-tftp', icon: '📁', desc: 'Cisco IOS va konfiguratsiyalar' },
  { role: 'aaa', label: 'AAA / RADIUS Server', tag: 'srv-aaa', icon: '🔐', desc: 'RADIUS autentifikatsiya xizmati' },
]

export function ServerRoleMenu({
  onSelect,
  activeRole,
  isCollapsed = false,
}: {
  onSelect: (role: ServerRole) => void
  activeRole: ServerRole | null
  isCollapsed?: boolean
}) {
  return (
    <div
      className={cn(
        'z-50 w-64 rounded-xl border border-border/80 bg-popover/95 p-1.5 shadow-2xl backdrop-blur-md animate-in fade-in zoom-in-95',
        isCollapsed ? 'absolute left-full top-0 ml-2' : 'absolute left-0 top-full mt-1.5'
      )}
    >
      <div className="flex items-center justify-between px-2 py-1 text-[10.5px] font-semibold text-muted-foreground border-b border-border/40 mb-1">
        <span>Server ixtisoslashgan rollari</span>
        <span className="text-[9px] uppercase tracking-wider text-primary font-mono">Presets</span>
      </div>
      <div className="flex flex-col gap-0.5 max-h-72 overflow-y-auto">
        {SERVER_ROLE_ITEMS.map((r) => (
          <button
            key={r.role}
            draggable
            onDragStart={(e) => {
              e.dataTransfer.setData('text/netlab-type', 'server')
              e.dataTransfer.setData('text/netlab-role', r.role)
              e.dataTransfer.effectAllowed = 'copy'
            }}
            onClick={() => onSelect(r.role)}
            className={cn(
              'flex items-center gap-2 rounded-lg px-2 py-1.5 text-left transition-colors hover:bg-accent/80 hover:text-foreground text-xs',
              activeRole === r.role && 'bg-accent text-foreground font-semibold ring-1 ring-primary/40'
            )}
          >
            <span className="text-base select-none shrink-0">{r.icon}</span>
            <div className="flex flex-col min-w-0 flex-1">
              <div className="flex items-center justify-between gap-1">
                <span className="text-[11.5px] font-medium text-foreground truncate">{r.label}</span>
                <span className="font-mono text-[9px] px-1 py-0.5 rounded bg-muted text-muted-foreground shrink-0 font-normal">
                  `{r.tag}`
                </span>
              </div>
              <span className="text-[9.5px] text-muted-foreground truncate">{r.desc}</span>
            </div>
          </button>
        ))}
      </div>
    </div>
  )
}

export interface PaletteItem {
  type: DeviceType
  label: string
  sublabel: string
  tooltip: string
}

export interface PaletteCategory {
  id: string
  title: string
  items: PaletteItem[]
}

export const PALETTE_CATEGORIES: PaletteCategory[] = [
  {
    id: 'network',
    title: 'Tarmoq (Network)',
    items: [
      { type: 'router', label: 'Router', sublabel: 'L3 Router', tooltip: 'Cisco IOS / FRR L3 Marshrutizator' },
      { type: 'switch', label: 'Switch', sublabel: 'L2 Switch', tooltip: 'L2 Standalone / SDN Kommutator' },
      { type: 'p4switch', label: 'P4 Switch', sublabel: 'BMv2 Switch', tooltip: 'BMv2 Dasturlanuvchi P4 Kommutator' },
      { type: 'sdnrouter', label: 'SDN Router', sublabel: 'OpenFlow', tooltip: 'SDN boshqaruvli L3 Router' },
      { type: 'wifiap', label: 'Wi-Fi AP', sublabel: '802.11ax/ac', tooltip: '802.11 ax/ac/n Simsiz Kirish Nuqtasi' },
    ],
  },
  {
    id: 'compute',
    title: 'Kompyuterlar (PC & End Devices)',
    items: [
      { type: 'host', label: 'Desktop PC', sublabel: 'Desktop', tooltip: 'Standart shaxsiy kompyuter (Desktop PC)' },
      { type: 'laptop', label: 'Noutbuk', sublabel: 'Laptop', tooltip: 'Portativ noutbuk (Ethernet va Wi-Fi)' },
      { type: 'workstation', label: 'Ish stansiyasi', sublabel: 'Workstation', tooltip: 'Yuqori unumdor ish stansiyasi (Workstation)' },
      { type: 'tablet', label: 'Planshet', sublabel: 'Tablet', tooltip: 'Portativ planshet (Wi-Fi va Sensor ekran)' },
      { type: 'server', label: 'Server', sublabel: 'Server 1U', tooltip: 'Tarmoq xizmatlari va dasturlar serveri' },
      { type: 'iot', label: 'IoT Sensor', sublabel: 'IoT / Kamera', tooltip: 'Aqlli IoT datchik / sensor va monitoring kamerasi' },
    ],
  },
  {
    id: 'telecom',
    title: 'Telefon & Aloqa (Phones & Mobile)',
    items: [
      { type: 'ipphone', label: 'VoIP IP Telefon', sublabel: 'VoIP Phone', tooltip: 'Cisco / SIP ovozli IP telefon (VoIP)' },
      { type: 'smartphone', label: 'Smartfon', sublabel: 'Mobile', tooltip: 'Zamonaviy smartfon (Wi-Fi mobil aloqa)' },
    ],
  },
]

export const ALL_PALETTE_ITEMS = PALETTE_CATEGORIES.flatMap((c) => c.items)

function SecTitle({
  children,
  onAdd,
  addTitle,
}: {
  children: React.ReactNode
  onAdd?: () => void
  addTitle?: string
}) {
  return (
    <div className="flex items-center justify-between px-1 text-[10px] font-semibold uppercase tracking-wider text-muted-foreground">
      {children}
      {onAdd && (
        <button title={addTitle} onClick={onAdd} className="rounded p-0.5 hover:bg-accent hover:text-foreground">
          <Plus className="h-3 w-3" />
        </button>
      )}
    </div>
  )
}

export function Sidebar() {
  const mode = useStore((s) => s.mode)
  const placeType = useStore((s) => s.placeType)
  const placeRole = useStore((s) => s.placeRole)
  const project = useStore((s) => s.project)
  const collapsed = useStore((s) => s.sidebarCollapsed)
  const [dlg, setDlg] = useState<null | 'p4' | 'sdn' | 'scenario'>(null)
  const [serverMenuOpen, setServerMenuOpen] = useState(false)
  const serverMenuRef = useRef<HTMLDivElement>(null)

  useEffect(() => {
    const onDocClick = (e: MouseEvent) => {
      if (serverMenuRef.current && !serverMenuRef.current.contains(e.target as Node)) {
        setServerMenuOpen(false)
      }
    }
    document.addEventListener('mousedown', onDocClick)
    return () => document.removeEventListener('mousedown', onDocClick)
  }, [])

  const tools: [typeof mode, string, string, React.ReactNode][] = [
    ['select', "Tanlash / ko'chirish", 'V', <MousePointer2 key="s" className="h-4 w-4" />],
    ['link', 'Kabel ulash', 'C', <Cable key="l" className="h-4 w-4" />],
    ['ping', 'Ping sinovi (Simple PDU)', 'P', <Radio key="p" className="h-4 w-4 text-emerald-400" />],
    ['delete', "O'chirish", 'D', <Trash2 key="d" className="h-4 w-4" />],
  ]

  // Yig'ilgan (Collapsed) Mini Rail ko'rinishi
  if (collapsed) {
    return (
      <aside className="glass flex h-full w-12 shrink-0 flex-col items-center gap-3 py-2.5 rounded-xl transition-all">
        <Tip content="Panelni kengaytirish">
          <Button variant="ghost" size="icon" className="h-7 w-7 text-muted-foreground hover:text-foreground" onClick={toggleSidebar}>
            <ChevronRight className="h-4 w-4" />
          </Button>
        </Tip>

        <div className="h-px w-6 bg-border/60" />

        {/* Asboblar */}
        <div className="flex flex-col gap-1.5">
          {tools.map(([m, label, key, icon]) => (
            <Tip key={m} content={`${label} (${key})`}>
              <Button
                variant={mode === m ? 'secondary' : 'ghost'}
                size="icon"
                className={cn('h-8 w-8', mode === m && 'bg-accent text-foreground shadow-sm')}
                onClick={() => setMode(m)}
              >
                {icon}
              </Button>
            </Tip>
          ))}
        </div>

        <div className="h-px w-6 bg-border/60" />

        {/* Tezkor Qurilmalar (Guruhlangan) */}
        <div className="flex flex-col gap-2 overflow-y-auto overflow-x-hidden py-1 w-full items-center">
          {PALETTE_CATEGORIES.map((cat, catIdx) => (
            <div key={cat.id} className="flex flex-col items-center gap-1.5 w-full">
              {catIdx > 0 && <div className="h-px w-6 bg-border/40 my-0.5" />}
              {cat.items.map((item) => {
                if (item.type === 'server') {
                  const isServerActive = mode === 'place' && placeType === 'server'
                  return (
                    <div key={item.type} ref={serverMenuRef} className="relative">
                      <Tip content={`Joylash: ${item.label} (Server rollari uchun bosing)`}>
                        <button
                          draggable
                          onDragStart={(e) => {
                            e.dataTransfer.setData('text/netlab-type', 'server')
                            if (placeRole) e.dataTransfer.setData('text/netlab-role', placeRole)
                            e.dataTransfer.effectAllowed = 'copy'
                          }}
                          onClick={() => setServerMenuOpen((v) => !v)}
                          className={cn(
                            'grid h-8 w-8 place-items-center rounded-lg border border-transparent p-1 transition-colors hover:border-border hover:bg-accent/50',
                            isServerActive && 'border-foreground/50 bg-accent text-foreground shadow-sm'
                          )}
                        >
                          <DeviceIcon type="server" role={placeRole || 'multi'} size={20} />
                        </button>
                      </Tip>
                      {serverMenuOpen && (
                        <ServerRoleMenu
                          isCollapsed
                          activeRole={placeRole}
                          onSelect={(role) => {
                            setMode('place', 'server', role)
                            setServerMenuOpen(false)
                          }}
                        />
                      )}
                    </div>
                  )
                }
                return (
                  <Tip key={item.type} content={`Joylash: ${item.label} (${item.tooltip})`}>
                    <button
                      draggable
                      onDragStart={(e) => {
                        e.dataTransfer.setData('text/netlab-type', item.type)
                        e.dataTransfer.effectAllowed = 'copy'
                      }}
                      onClick={() => setMode(mode === 'place' && placeType === item.type ? 'select' : 'place', item.type)}
                      className={cn(
                        'grid h-8 w-8 place-items-center rounded-lg border border-transparent p-1 transition-colors hover:border-border hover:bg-accent/50',
                        mode === 'place' && placeType === item.type && 'border-foreground/50 bg-accent text-foreground shadow-sm'
                      )}
                    >
                      <DeviceIcon type={item.type} size={20} />
                    </button>
                  </Tip>
                )
              })}
            </div>
          ))}
        </div>
      </aside>
    )
  }

  // To'liq Kengaytirilgan ko'rinish
  return (
    <aside className="glass flex h-full min-h-0 w-[228px] shrink-0 flex-col gap-3.5 overflow-auto rounded-xl p-3 text-xs transition-all">
      {/* Sarlavha va Yig'ish tugmasi */}
      <div className="flex items-center justify-between pb-1 border-b border-border/40">
        <span className="font-semibold text-foreground text-xs">Asboblar paneli</span>
        <Tip content="Panelni yig'ish (bo'sh joyni ko'paytirish)">
          <Button variant="ghost" size="icon" className="h-6 w-6 text-muted-foreground hover:text-foreground" onClick={toggleSidebar}>
            <ChevronLeft className="h-3.5 w-3.5" />
          </Button>
        </Tip>
      </div>

      {/* Asboblar (Select, Link, Ping, Delete) */}
      <div className="flex flex-col gap-1">
        <SecTitle>Rejimlar</SecTitle>
        <div className="flex flex-col gap-0.5">
          {tools.map(([m, label, key, icon]) => (
            <button
              key={m}
              onClick={() => setMode(m)}
              className={cn(
                'flex items-center gap-2 rounded-md px-2 py-1.5 text-xs text-muted-foreground transition-colors hover:bg-accent hover:text-foreground',
                mode === m && 'bg-accent text-foreground font-medium shadow-sm'
              )}
            >
              {icon}
              <span>{label}</span>
              <span className="kbd ml-auto">{key}</span>
            </button>
          ))}
        </div>
      </div>

      {/* Guruhlangan Qurilmalar Palitrasi */}
      <div className="flex flex-col gap-3">
        {PALETTE_CATEGORIES.map((cat) => (
          <div key={cat.id} className="flex flex-col gap-1.5">
            <SecTitle>{cat.title}</SecTitle>
            <div className="grid grid-cols-2 gap-1.5">
              {cat.items.map((item) => {
                const isActive = mode === 'place' && placeType === item.type
                if (item.type === 'server') {
                  return (
                    <div key={item.type} ref={serverMenuRef} className="relative col-span-2">
                      <div
                        className={cn(
                          'group relative flex items-center justify-between rounded-lg border border-border/40 bg-card/30 p-1.5 text-left text-muted-foreground transition-all hover:border-foreground/30 hover:bg-accent/40 hover:text-foreground',
                          isActive && 'border-foreground/60 bg-accent text-foreground font-semibold shadow-sm'
                        )}
                      >
                        <button
                          draggable
                          onDragStart={(e) => {
                            e.dataTransfer.setData('text/netlab-type', 'server')
                            if (placeRole) e.dataTransfer.setData('text/netlab-role', placeRole)
                            e.dataTransfer.effectAllowed = 'copy'
                          }}
                          onClick={() => setMode(isActive ? 'select' : 'place', 'server', placeRole || 'multi')}
                          className="flex items-center gap-2 flex-1 min-w-0"
                          title="Server joylash — bosing va kanvasga joylang"
                        >
                          <DeviceIcon type="server" role={placeRole || 'multi'} size={22} className="transition-transform group-hover:scale-110 shrink-0" />
                          <div className="flex flex-col min-w-0 flex-1">
                            <span className="truncate text-[10.5px] leading-tight font-medium text-foreground">
                              {placeRole && placeRole !== 'multi' ? serverRoleLabel(placeRole) : item.label}
                            </span>
                            <span className="text-[9px] text-muted-foreground truncate">
                              {placeRole && placeRole !== 'multi' ? `Rol: ${placeRole}` : 'Rol tanlash uchun ▾'}
                            </span>
                          </div>
                        </button>
                        <Button
                          variant="ghost"
                          size="icon"
                          className="h-6 w-6 shrink-0 text-muted-foreground hover:text-foreground hover:bg-accent/70"
                          title="Server ixtisoslashgan rollari (Web, DNS, DHCP, Syslog, TFTP, AAA)"
                          onClick={(e) => {
                            e.stopPropagation()
                            setServerMenuOpen((v) => !v)
                          }}
                        >
                          <ChevronDown className={cn('h-3.5 w-3.5 transition-transform', serverMenuOpen && 'rotate-180 text-foreground')} />
                        </Button>
                      </div>
                      {serverMenuOpen && (
                        <ServerRoleMenu
                          activeRole={placeRole}
                          onSelect={(role) => {
                            setMode('place', 'server', role)
                            setServerMenuOpen(false)
                          }}
                        />
                      )}
                    </div>
                  )
                }
                return (
                  <Tip key={item.type} content={`${item.label} — ${item.tooltip} (Bosing yoki kanvasga sudrang)`}>
                    <button
                      draggable
                      onDragStart={(e) => {
                        e.dataTransfer.setData('text/netlab-type', item.type)
                        e.dataTransfer.effectAllowed = 'copy'
                      }}
                      onClick={() => setMode(isActive ? 'select' : 'place', item.type)}
                      title={`${item.label}: Bosing va kanvasga joylang (yoki sudrang). Shift — bir nechta.`}
                      className={cn(
                        'group relative flex flex-col items-center gap-1 rounded-lg border border-border/40 bg-card/30 px-1 py-2 text-center text-[10.5px] text-muted-foreground transition-all hover:border-foreground/30 hover:bg-accent/40 hover:text-foreground',
                        isActive && 'border-foreground/60 bg-accent text-foreground font-semibold shadow-sm'
                      )}
                    >
                      <DeviceIcon type={item.type} size={22} className="transition-transform group-hover:scale-110" />
                      <span className="truncate w-full px-0.5 text-[10px] leading-tight font-medium">
                        {item.label}
                      </span>
                    </button>
                  </Tip>
                )
              })}
            </div>
          </div>
        ))}
      </div>

      {/* Dasturlash va Ssenariylar */}
      <div className="flex flex-col gap-2.5 mt-auto pt-2 border-t border-border/40">
        <ResList
          title="P4 Dasturlar"
          icon={<Cpu className="h-3.5 w-3.5 text-sky-400" />}
          items={Object.keys(project.p4_programs).map((n) => [n, '.p4'])}
          empty="yo'q"
          onAdd={() => setDlg('p4')}
          onOpen={(n) => openWin('p4', n, { w: 880, h: 640 })}
        />
        <ResList
          title="SDN Kontrollerlar"
          icon={<Network className="h-3.5 w-3.5 text-emerald-400" />}
          items={Object.entries(project.controllers).map(([n, c]) => [n, ':' + c.port])}
          empty="yo'q"
          onAdd={() => setDlg('sdn')}
          onOpen={(n) => openWin('sdn', n, { w: 880, h: 660 })}
        />
        <ResList
          title="Ssenariylar"
          icon={<LineChart className="h-3.5 w-3.5 text-purple-400" />}
          items={Object.entries(project.scenarios || {}).map(([n, sc]) => [n, `${(sc.apps || []).length} ilova`])}
          empty="yo'q"
          onAdd={() => setDlg('scenario')}
          onOpen={(n) => openWin('scenario', n, { w: 940, h: 680 })}
        />
      </div>

      <NewResourceDialog kind={dlg} onClose={() => setDlg(null)} />
    </aside>
  )
}

function ResList({
  title,
  icon,
  items,
  empty,
  onAdd,
  onOpen,
}: {
  title: string
  icon: React.ReactNode
  items: [string, string][]
  empty: string
  onAdd: () => void
  onOpen: (n: string) => void
}) {
  return (
    <div className="flex flex-col gap-1">
      <SecTitle onAdd={onAdd} addTitle={'Yangi: ' + title}>
        {title}
      </SecTitle>
      {!items.length && <div className="px-1 text-[10.5px] text-muted-foreground/60">{empty}</div>}
      {items.map(([n, tag]) => (
        <button
          key={n}
          onClick={() => onOpen(n)}
          className="flex items-center gap-2 rounded-md px-2 py-1 text-xs text-muted-foreground hover:bg-accent hover:text-foreground transition-colors"
        >
          {icon}
          <span className="truncate">{n}</span>
          <span className="ml-auto font-mono text-[10px] opacity-60">{tag}</span>
        </button>
      ))}
    </div>
  )
}

function NewResourceDialog({ kind, onClose }: { kind: null | 'p4' | 'sdn' | 'scenario'; onClose: () => void }) {
  const templates = useStore((s) => s.templates)
  const [name, setName] = useState('')
  const [ctrlType, setCtrlType] = useState<ControllerType>('ryu')
  const [tpl, setTpl] = useState<string>('')
  const tpls = kind === 'p4' ? templates.p4 : kind === 'sdn' ? templates.sdn : {}

  const CTRL_TYPE_OPTIONS = [
    { value: 'ryu', label: 'Ryu / os-ken (OpenFlow 1.3 Python)' },
    { value: 'pox', label: 'POX (OpenFlow 1.0 klassik)' },
    { value: 'onos', label: 'ONOS (Carrier-grade Docker)' },
    { value: 'odl', label: 'OpenDaylight (Enterprise ODL)' },
    { value: 'floodlight', label: 'Floodlight (Java OpenFlow)' },
    { value: 'remote', label: 'Remote Controller (Tashqi IP:Port)' },
  ]

  const create = () => {
    const n = name.trim()
    const p = useStore.getState().project
    if (kind === 'scenario') {
      if (!/^[A-Za-z0-9_-]{1,30}$/.test(n)) return toast('Nom: harf/raqam/_/- (1-30)', 'error')
      if (p.scenarios[n]) return toast('Bu nom band', 'error')
      mutate((q) => {
        q.scenarios[n] = { duration: 30, apps: [], events: [] }
      })
      openWin('scenario', n, { w: 940, h: 680 })
    } else {
      const re = kind === 'p4' ? /^[a-z][a-z0-9_]{0,23}$/ : /^[a-z][a-z0-9_]{0,15}$/
      if (!re.test(n)) return toast(kind === 'p4' ? 'Nom: kichik harf, [a-z0-9_], 1-24' : 'Nom: kichik harf, [a-z0-9_], 1-16', 'error')
      const src = tpl && tpl !== '__empty__' ? tpls[tpl] : ''
      if (kind === 'p4') {
        if (p.p4_programs[n]) return toast('Bu nom band', 'error')
        mutate((q) => {
          q.p4_programs[n] = src
        })
        openWin('p4', n, { w: 880, h: 640 })
      } else {
        if (p.controllers[n]) return toast('Bu nom band', 'error')
        const used = Object.values(p.controllers).map((c) => c.port)
        let port = 6653
        while (used.includes(port)) port++
        const isRemoteLike = ctrlType === 'remote' || ctrlType === 'onos' || ctrlType === 'odl' || ctrlType === 'floodlight'
        mutate((q) => {
          q.controllers[n] = {
            type: ctrlType,
            port,
            code: ctrlType === 'ryu' ? (src || tpls['l2_learning'] || '') : (ctrlType === 'pox' ? (src || '') : ''),
            modules: ctrlType === 'pox' ? 'forwarding.l2_learning' : undefined,
            ip: isRemoteLike ? '127.0.0.1' : undefined,
          }
        })
        openWin('sdn', n, { w: 880, h: 660 })
      }
    }
    setName('')
    setTpl('')
    onClose()
  }

  const title = kind === 'p4' ? 'Yangi P4 dastur' : kind === 'sdn' ? 'Yangi SDN kontroller' : 'Yangi ssenariy'

  return (
    <Dialog
      open={!!kind}
      onOpenChange={(o) => !o && onClose()}
      title={title}
      description={
        kind === 'scenario'
          ? 'Ssenariy = trafik ilovalari (UDP/TCP/ping) + vaqtli hodisalar. Natijalarni solishtirish uchun ishlatiladi.'
          : kind === 'sdn'
          ? 'SDN Kontroller: OpenFlow switchlar va SDN routerlar oqim jadvalini (Flow Table) markazlashgan boshqaradi.'
          : undefined
      }
      footer={
        <>
          <Button variant="ghost" onClick={onClose}>
            Bekor
          </Button>
          <Button onClick={create}>Yaratish</Button>
        </>
      }
    >
      <Field label="Nom">
        <Input
          autoFocus
          value={name}
          onChange={(e) => setName(e.target.value)}
          placeholder={kind === 'p4' ? 'my_router' : kind === 'sdn' ? 'c1' : 'uzilish'}
          onKeyDown={(e) => e.key === 'Enter' && create()}
        />
      </Field>

      {kind === 'sdn' && (
        <Field label="Kontroller turi">
          <Select
            value={ctrlType}
            onChange={(v) => {
              const ct = v as ControllerType
              setCtrlType(ct)
              if (ct === 'ryu') setTpl('l2_learning')
            }}
            options={CTRL_TYPE_OPTIONS}
          />
        </Field>
      )}

      {kind === 'sdn' && ctrlType === 'ryu' && (
        <Field label="Dastlabki shablon">
          <Select
            value={tpl || 'l2_learning'}
            onChange={setTpl}
            options={[
              { value: '__empty__', label: "— bo'sh —" },
              ...Object.keys(tpls).map((t) => ({ value: t, label: 'shablon: ' + t })),
            ]}
          />
        </Field>
      )}

      {kind === 'p4' && (
        <Field label="Asos">
          <Select
            value={tpl || Object.keys(tpls)[0] || '__empty__'}
            onChange={setTpl}
            options={[
              { value: '__empty__', label: "— bo'sh —" },
              ...Object.keys(tpls).map((t) => ({ value: t, label: 'shablon: ' + t })),
            ]}
          />
        </Field>
      )}
    </Dialog>
  )
}
