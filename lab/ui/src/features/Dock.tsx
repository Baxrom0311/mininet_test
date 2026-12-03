import { Suspense, lazy, useEffect, useRef, useState } from 'react'
import { ChevronDown, ChevronUp, Download, Flame, Pause, Play, StopCircle, Trash, Zap, Activity, Scissors, ExternalLink } from 'lucide-react'
import { Button } from '@/components/ui/button'
import { Checkbox } from '@/components/ui/checkbox'
import { Segmented } from '@/components/ui/tabs'
import { toast } from '@/components/ui/toast'
import { emit, on } from '@/lib/bus'
import { PROTO_COLORS, clock, storage } from '@/lib/format'
import { openWin, useStore } from '@/lib/store'
import { setHiddenProtos } from './Canvas'
import { LivePacketDrawer } from './LivePacketDrawer'
import { api, formatApiError, readApiError } from '@/lib/api'
import { cn } from '@/lib/utils'

const ClusterCliDrawer = lazy(() => import('./ClusterCliDrawer').then((m) => ({ default: m.ClusterCliDrawer })))
const FailureReRoutePane = lazy(() => import('./FailureReRoutePane').then((m) => ({ default: m.FailureReRoutePane })))
const OPNETDESTelemetryPane = lazy(() => import('./OPNETDESTelemetryPane').then((m) => ({ default: m.OPNETDESTelemetryPane })))

const DockFallback = () => <div className="grid flex-1 place-items-center text-xs text-muted-foreground">Yuklanmoqda…</div>

type Pkt = { ts: number; link: string; dir: string; proto: string; summary: string }
type Log = { ts: number; level: string; msg: string; device?: string }

export const logLocal = (level: string, msg: string, device?: string) => emit('ev:log', { ts: Date.now() / 1000, level, msg, device })

export function Dock({ collapsed, onToggle }: { collapsed: boolean; onToggle: () => void }) {
  const [tab, setTab] = useState<'wireshark' | 'des' | 'failure' | 'cluster' | 'chaos' | 'pkt' | 'log'>('wireshark')
  const [paused, setPaused] = useState(false)
  const [hidden, setHidden] = useState<Set<string>>(() => new Set(storage.get<string[]>('netlab.hiddenProto', ['STP', 'LLDP', 'IPv6'])))
  const pkts = useRef<Pkt[]>([]), logs = useRef<Log[]>([])
  const [, force] = useState(0)
  const [count, setCount] = useState(0)
  const body = useRef<HTMLDivElement>(null)
  const pausedRef = useRef(paused); pausedRef.current = paused

  useEffect(() => { setHiddenProtos(hidden); storage.set('netlab.hiddenProto', [...hidden]) }, [hidden])
  useEffect(() => {
    let pending = false
    const schedule = () => { if (!pending) { pending = true; requestAnimationFrame(() => { pending = false; force((x) => x + 1) }) } }
    const a = on('ev:packet', (p: Pkt) => {
      setCount((c) => c + 1)
      if (pausedRef.current) return
      pkts.current.push(p); if (pkts.current.length > 2000) pkts.current.splice(0, 500)
      schedule()
    })
    const b = on('ev:log', (e: Log) => {
      logs.current.push(e); if (logs.current.length > 1000) logs.current.splice(0, 200)
      if (e.level === 'error') toast((e.device ? e.device + ': ' : '') + e.msg, 'error')
      schedule()
    })
    return () => { a(); b() }
  })
  useEffect(() => { if (body.current) body.current.scrollTop = 1e9 })

  const project = useStore.getState().project
  const linkName = (lid: string, dir: string) => {
    const l = project.links[lid]; if (!l) return lid
    const [a, b] = dir === 'ba' ? [l.b, l.a] : [l.a, l.b]
    return `${a.dev}:${a.port} → ${b.dev}:${b.port}`
  }
  const rows = tab === 'pkt' ? pkts.current.filter((p) => !hidden.has(p.proto)).slice(-300) : []

  const exportPcap = async () => {
    try {
      const payload = pkts.current.length > 0 ? pkts.current : rows
      if (payload.length === 0) {
        return toast("Eksport qilish uchun paketlar yo'q", 'warn')
      }
      const res = await fetch('/api/telemetry/pcap/export', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ packets: payload, filename: `capture_${Date.now()}.pcap` }),
      })
      if (!res.ok) throw new Error(await readApiError(res, 'PCAP yaratishda xatolik'))
      const blob = await res.blob()
      const a = document.createElement('a')
      a.href = URL.createObjectURL(blob)
      a.download = `netlab_capture_${Date.now()}.pcap`
      a.click()
      setTimeout(() => URL.revokeObjectURL(a.href), 2000)
      toast("Wireshark PCAP fayli yuklab olindi", 'ok')
    } catch (e: unknown) {
      toast(`Xatolik: ${formatApiError(e, 'PCAP yaratishda xatolik')}`, 'error')
    }
  }

  const DOCK_TABS: { value: typeof tab; label: React.ReactNode }[] = [
    { value: 'wireshark', label: 'Mini-Wireshark' },
    { value: 'des', label: 'OPNET DES Telemetriya' },
    { value: 'failure', label: 'Failure & Re-Route' },
    { value: 'cluster', label: 'Cluster CLI' },
    { value: 'chaos', label: 'Chaos Monkey' },
    { value: 'pkt', label: 'Klassik Paketlar' },
    { value: 'log', label: 'Hodisalar' },
  ]

  if (tab === 'wireshark') {
    return (
      <div className="flex flex-col h-full w-full">
        <div className="flex items-center gap-3 border-b px-2 py-1 bg-card/40">
          <Segmented
            value={tab}
            onChange={setTab}
            items={DOCK_TABS}
          />
        </div>
        <LivePacketDrawer collapsed={collapsed} onToggle={onToggle} className="flex-1 rounded-t-none border-t-0" />
      </div>
    )
  }

  if (tab === 'des') {
    return (
      <div className="flex flex-col h-full w-full">
        <div className="flex items-center justify-between border-b px-2 py-1 bg-card/40">
          <Segmented
            value={tab}
            onChange={setTab}
            items={DOCK_TABS}
          />
          <Button size="icon" variant="ghost" className="h-7 w-7" onClick={onToggle}>
            {collapsed ? <ChevronUp /> : <ChevronDown />}
          </Button>
        </div>
        {!collapsed && <Suspense fallback={<DockFallback />}><OPNETDESTelemetryPane /></Suspense>}
      </div>
    )
  }

  if (tab === 'failure') {
    return (
      <div className="flex flex-col h-full w-full">
        <div className="flex items-center justify-between border-b px-2 py-1 bg-card/40">
          <Segmented
            value={tab}
            onChange={setTab}
            items={DOCK_TABS}
          />
          <Button size="icon" variant="ghost" className="h-7 w-7" onClick={onToggle}>
            {collapsed ? <ChevronUp /> : <ChevronDown />}
          </Button>
        </div>
        {!collapsed && <Suspense fallback={<DockFallback />}><FailureReRoutePane /></Suspense>}
      </div>
    )
  }

  if (tab === 'cluster') {
    return (
      <div className="flex flex-col h-full w-full">
        <div className="flex items-center gap-3 border-b px-2 py-1 bg-card/40">
          <Segmented
            value={tab}
            onChange={setTab}
            items={DOCK_TABS}
          />
        </div>
        <Suspense fallback={<DockFallback />}>
          <ClusterCliDrawer collapsed={collapsed} onToggle={onToggle} className="flex-1 rounded-t-none border-t-0" />
        </Suspense>
      </div>
    )
  }

  if (tab === 'chaos') {
    return (
      <div className="flex flex-col h-full w-full">
        <div className="flex items-center gap-3 border-b px-2 py-1 bg-card/40">
          <Segmented
            value={tab}
            onChange={setTab}
            items={DOCK_TABS}
          />
          <div className="flex-1" />
          <Button
            size="xs"
            variant="outline"
            className="text-xs text-rose-400 border-rose-500/40"
            onClick={() => openWin('chaos', 'studio', { w: 1080, h: 700 })}
          >
            <ExternalLink className="h-3 w-3 mr-1" /> To'liq Studiya
          </Button>
          <Button size="icon" variant="ghost" className="h-7 w-7" onClick={onToggle}>
            {collapsed ? <ChevronUp /> : <ChevronDown />}
          </Button>
        </div>
        {!collapsed && <ChaosMiniDock />}
      </div>
    )
  }

  return (
    <section className="glass flex min-h-0 flex-col overflow-hidden rounded-xl">
      <div className="flex items-center gap-3 border-b px-2 py-1.5">
        <Segmented
          value={tab}
          onChange={setTab}
          items={DOCK_TABS}
        />
        {tab === 'pkt' && !collapsed && (
          <div className="flex flex-wrap gap-x-2 gap-y-0.5">
            {Object.keys(PROTO_COLORS).map((p) => (
              <Checkbox key={p} checked={!hidden.has(p)} label={<span style={{ color: PROTO_COLORS[p] }} className="text-[11px]">{p}</span>}
                onChange={(v) => setHidden((s) => { const n = new Set(s); if (v) n.delete(p); else n.add(p); return n })} />
            ))}
          </div>
        )}
        <div className="flex-1" />
        <span className="text-[11px] text-muted-foreground">{count} paket</span>
        {tab === 'pkt' && (
          <Button size="xs" variant="ghost" onClick={exportPcap} title="Barcha ushlangan paketlarni Wireshark (.pcap) formatida yuklab olish">
            <Download className="h-3 w-3 mr-1" /> PCAP
          </Button>
        )}
        <Button size="xs" variant="ghost" onClick={() => setPaused(!paused)}>{paused ? <><Play /> Davom</> : <><Pause /> Pauza</>}</Button>
        <Button size="xs" variant="ghost" onClick={() => { (tab === 'pkt' ? pkts : logs).current = []; force((x) => x + 1) }}><Trash /> Tozalash</Button>
        <Button size="icon" variant="ghost" className="h-7 w-7" onClick={onToggle}>{collapsed ? <ChevronUp /> : <ChevronDown />}</Button>
      </div>
      {!collapsed && (
        <div ref={body} className="min-h-0 flex-1 overflow-auto font-mono text-[11.5px]">
          {tab === 'pkt' ? rows.map((p, i) => (
            <div
              key={i}
              onClick={() => openWin('pdu', `pkt_${p.ts}_${i}`, { arg: p, w: 720, h: 540 })}
              className="grid grid-cols-[76px_160px_60px_1fr] gap-2.5 whitespace-nowrap border-b border-border/40 px-3 py-0.5 cursor-pointer hover:bg-accent/50 transition-colors"
              title="PDU tafsilotlarini ochish uchun bosing"
            >
              <span className="text-muted-foreground">{clock(p.ts)}</span><span className="truncate">{linkName(p.link, p.dir)}</span>
              <span className="font-bold" style={{ color: PROTO_COLORS[p.proto] || PROTO_COLORS.other }}>{p.proto}</span>
              <span className="truncate" title={p.summary}>{p.summary}</span>
            </div>
          )) : logs.current.slice(-300).map((e, i) => (
            <div key={i} className="grid grid-cols-[76px_72px_1fr] gap-2.5 border-b border-border/40 px-3 py-0.5">
              <span className="text-muted-foreground">{clock(e.ts)}</span>
              <span className={cn(e.level === 'ok' && 'text-success', e.level === 'error' && 'text-destructive', e.level === 'warn' && 'text-warning')}>{e.device || e.level}</span>
              <span className="whitespace-pre-wrap">{e.msg}</span>
            </div>
          ))}
        </div>
      )}
    </section>
  )
}

function ChaosMiniDock() {
  const [status, setStatus] = useState<any>({ active: false, active_count: 0, events: [] })
  const [loading, setLoading] = useState(false)

  const fetchStatus = async () => {
    try {
      const res = await api.get('/api/chaos/status')
      if (res) setStatus(res)
    } catch {
      /* ignore */
    }
  }

  useEffect(() => {
    fetchStatus()
    const timer = setInterval(fetchStatus, 2000)
    return () => clearInterval(timer)
  }, [])

  const emergencyStop = async () => {
    setLoading(true)
    try {
      await api.post('/api/chaos/stop', {})
      toast("EMERGENCY STOP: Barcha xaos to'xtatildi, kabellar UP holatiga qaytarildi", 'ok')
      fetchStatus()
    } catch (e: unknown) {
      toast(`Xato: ${formatApiError(e)}`, 'error')
    } finally {
      setLoading(false)
    }
  }

  const quickStart = async (preset: string) => {
    try {
      await api.post('/api/chaos/start', { preset, params: { duration_s: 20 } })
      toast(`Xaos (${preset}) ishga tushirildi`, 'warn')
      fetchStatus()
    } catch (e: unknown) {
      toast(`Xato: ${formatApiError(e)}`, 'error')
    }
  }

  return (
    <div className="flex flex-col h-full overflow-hidden p-2.5 gap-2 bg-card/20">
      <div className="flex flex-wrap items-center justify-between gap-2 p-2 rounded-lg border bg-card/60">
        <div className="flex items-center gap-2">
          <Flame className={cn("h-4 w-4", status.active ? "text-rose-500 animate-bounce" : "text-muted-foreground")} />
          <span className="text-xs font-semibold">
            {status.active ? `⚠️ XAOS FAOL: ${status.active_count} ta buzilish` : "Xaos Monkey Tayyor (Normal Rejim)"}
          </span>
        </div>
        <div className="flex items-center gap-1.5">
          <Button
            size="xs"
            variant="destructive"
            className="font-bold text-xs shadow-sm shadow-rose-600/30"
            onClick={emergencyStop}
            disabled={loading}
          >
            <StopCircle className="h-3.5 w-3.5 mr-1" />
            EMERGENCY STOP
          </Button>
        </div>
      </div>

      <div className="flex flex-wrap items-center gap-2">
        <span className="text-[11px] text-muted-foreground font-medium">Tezkor Ssenariylar:</span>
        <Button size="xs" variant="outline" className="text-amber-400 border-amber-500/30 h-6 text-[11px]" onClick={() => quickStart('link_flapping')}>
          <Activity className="h-3 w-3 mr-1" /> 1. Link Flap (2.5s)
        </Button>
        <Button size="xs" variant="outline" className="text-orange-400 border-orange-500/30 h-6 text-[11px]" onClick={() => quickStart('latency_jitter_surge')}>
          <Zap className="h-3 w-3 mr-1" /> 2. Surge (+100ms)
        </Button>
        <Button size="xs" variant="outline" className="text-rose-400 border-rose-500/30 h-6 text-[11px]" onClick={() => quickStart('split_brain_partition')}>
          <Scissors className="h-3 w-3 mr-1" /> 3. Split-Brain
        </Button>
        <Button size="xs" variant="outline" className="text-red-400 border-red-500/30 h-6 text-[11px]" onClick={() => quickStart('random_chaos_storm')}>
          <Flame className="h-3 w-3 mr-1" /> 4. Chaos Storm
        </Button>
      </div>

      <div className="flex-1 overflow-auto rounded border border-border/40 bg-card/30 p-2 font-mono text-[11px] space-y-1">
        {status.events?.length === 0 ? (
          <div className="text-center py-4 text-muted-foreground">Hozircha xaos voqealari yo'q.</div>
        ) : (
          status.events?.slice(0, 15).map((ev: any) => (
            <div key={ev.id} className="flex items-center gap-2 text-muted-foreground">
              <span className="text-[10px]">{clock(ev.timestamp)}</span>
              <span className={cn(
                "font-bold text-[10px] uppercase",
                ev.severity === 'error' && 'text-rose-400',
                ev.severity === 'warn' && 'text-amber-400',
                ev.severity === 'ok' && 'text-emerald-400',
                ev.severity === 'info' && 'text-sky-400'
              )}>
                [{ev.type}]
              </span>
              <span className="truncate text-foreground/85">{ev.message}</span>
            </div>
          ))
        )}
      </div>
    </div>
  )
}
