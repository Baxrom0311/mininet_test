import { useEffect, useState } from 'react'
import {
  Activity,
  Clock,
  Flame,
  Play,
  RefreshCw,
  Scissors,
  ShieldCheck,
  StopCircle,
  Zap,
} from 'lucide-react'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Card } from '@/components/ui/card'
import { Input } from '@/components/ui/input'
import { toast } from '@/components/ui/toast'
import { api, formatApiError } from '@/lib/api'
import { on } from '@/lib/bus'
import { type Win, useStore } from '@/lib/store'
import { cn } from '@/lib/utils'
import { WindowFrame } from './WindowFrame'

interface ChaosEvent {
  id: string
  timestamp: number
  type: string
  severity: 'info' | 'warn' | 'error' | 'ok'
  target: string
  message: string
}

interface ChaosJob {
  id: string
  type: string
  name: string
  targets: string[]
  started_at: number
  duration_s: number
  elapsed_s: number
  params: Record<string, any>
  is_running: boolean
}

interface ChaosStatus {
  active: boolean
  active_count: number
  active_jobs: ChaosJob[]
  affected_links: string[]
  events_count: number
  events: ChaosEvent[]
}

export function ChaosStudio({ win }: { win?: Win }) {
  const project = useStore((s) => s.project)
  const links = Object.keys(project.links || {})
  const devices = Object.keys(project.devices || {})

  const [status, setStatus] = useState<ChaosStatus>({
    active: false,
    active_count: 0,
    active_jobs: [],
    affected_links: [],
    events_count: 0,
    events: [],
  })
  const [actionLoading, setActionLoading] = useState<string | null>(null)

  // Preset sozlamalari
  const [flapInterval, setFlapInterval] = useState<number>(2.5)
  const [flapDuration, setFlapDuration] = useState<number>(30)
  const [selectedFlapLinks] = useState<string[]>([])

  const [surgeDelay, setSurgeDelay] = useState<number>(100)
  const [surgeJitter] = useState<number>(25)
  const [surgeLoss, setSurgeLoss] = useState<number>(25)
  const [surgeDuration, setSurgeDuration] = useState<number>(20)

  const [splitDuration, setSplitDuration] = useState<number>(25)
  const [stormDuration, setStormDuration] = useState<number>(30)
  const [stormInterval, setStormInterval] = useState<number>(3.0)

  // Statusni serverdan olish
  const fetchStatus = async () => {
    try {
      const res = await api.get<ChaosStatus>('/api/chaos/status')
      if (res) setStatus(res)
    } catch {
      // Backend ulanish xatosi bo'lsa indamaydi
    }
  }

  useEffect(() => {
    fetchStatus()
    const timer = setInterval(fetchStatus, 1500)
    const unsub = on('ev:packet', () => {}) // Keep bus active
    return () => {
      clearInterval(timer)
      unsub()
    }
  }, [])

  // Emergency Stop
  const handleEmergencyStop = async () => {
    setActionLoading('emergency_stop')
    try {
      const res = await api.post<any>('/api/chaos/stop', {})
      if (res?.ok) {
        toast(`FAVQULODDA TIKLASH: ${res.restored_links_count || 0} ta kabel UP holatiga qaytarildi!`, 'ok')
      } else {
        toast('Barcha xaos toxtatildi', 'ok')
      }
      await fetchStatus()
    } catch (e: unknown) {
      toast(`Xatolik: ${formatApiError(e)}`, 'error')
    } finally {
      setActionLoading(null)
    }
  }

  // Muayyan ishni to'xtatish
  const handleStopJob = async (jobId: string) => {
    setActionLoading(jobId)
    try {
      await api.post<any>('/api/chaos/stop', { job_id: jobId })
      toast(`Jarayon (${jobId}) to'xtatildi`, 'info')
      await fetchStatus()
    } catch (e: unknown) {
      toast(`Xatolik: ${formatApiError(e)}`, 'error')
    } finally {
      setActionLoading(null)
    }
  }

  // 1. Link Flapping
  const startFlapping = async () => {
    if (links.length === 0) {
      return toast("Tarmoqda kabellar yo'q! Avval topologiyani yarating.", 'warn')
    }
    setActionLoading('link_flapping')
    try {
      const targetLinks = selectedFlapLinks.length > 0 ? selectedFlapLinks : links.slice(0, 2)
      await api.post('/api/chaos/start', {
        preset: 'link_flapping',
        params: {
          interval_s: flapInterval,
          duration_s: flapDuration,
          link_ids: targetLinks,
        },
      })
      toast(`Link Flapping ishga tushdi: ${targetLinks.join(', ')}`, 'warn')
      await fetchStatus()
    } catch (e: unknown) {
      toast(`Xatolik: ${formatApiError(e)}`, 'error')
    } finally {
      setActionLoading(null)
    }
  }

  // 2. Latency & Jitter Surge
  const startSurge = async () => {
    if (links.length === 0) {
      return toast("Tarmoqda kabellar yo'q!", 'warn')
    }
    setActionLoading('latency_jitter_surge')
    try {
      await api.post('/api/chaos/start', {
        preset: 'latency_jitter_surge',
        params: {
          extra_delay_ms: surgeDelay,
          jitter_ms: surgeJitter,
          loss_percent: surgeLoss,
          duration_s: surgeDuration,
        },
      })
      toast(`Latency Surge boshlandi: +${surgeDelay}ms, ${surgeLoss}% loss`, 'warn')
      await fetchStatus()
    } catch (e: unknown) {
      toast(`Xatolik: ${formatApiError(e)}`, 'error')
    } finally {
      setActionLoading(null)
    }
  }

  // 3. Split-Brain Partition
  const startSplitBrain = async () => {
    if (devices.length < 2 || links.length === 0) {
      return toast('Split-Brain uchun kamida 2 ta qurilma va kabel kerak', 'warn')
    }
    setActionLoading('split_brain_partition')
    try {
      await api.post('/api/chaos/start', {
        preset: 'split_brain_partition',
        params: {
          duration_s: splitDuration,
        },
      })
      toast('Split-Brain bo\'linishi boshlandi! VRRP/BGP ajratildi', 'warn')
      await fetchStatus()
    } catch (e: unknown) {
      toast(`Xatolik: ${formatApiError(e)}`, 'error')
    } finally {
      setActionLoading(null)
    }
  }

  // 4. Random Chaos Storm
  const startStorm = async () => {
    if (links.length === 0) {
      return toast("Tarmoqda kabellar yo'q!", 'warn')
    }
    setActionLoading('random_chaos_storm')
    try {
      await api.post('/api/chaos/start', {
        preset: 'random_chaos_storm',
        params: {
          interval_s: stormInterval,
          duration_s: stormDuration,
          intensity: 'high',
        },
      })
      toast('Chaos Monkey bo\'roni ishga tushdi!', 'warn')
      await fetchStatus()
    } catch (e: unknown) {
      toast(`Xatolik: ${formatApiError(e)}`, 'error')
    } finally {
      setActionLoading(null)
    }
  }

  const formatTime = (ts: number) => {
    const d = new Date(ts * 1000)
    return d.toLocaleTimeString([], { hour: '2-digit', minute: '2-digit', second: '2-digit' })
  }

  const bodyContent = (
    <div className="flex h-full min-h-0 flex-1 flex-col overflow-y-auto p-4 gap-4 bg-background/50">
      {/* ─── 1. BOSH TIZIM STATUSI VA EMERGENCY STOP ─── */}
      <div
        className={cn(
          'flex flex-col sm:flex-row items-start sm:items-center justify-between gap-3 p-4 rounded-xl border transition-all duration-300',
          status.active
            ? 'bg-rose-950/30 border-rose-600/50 shadow-[0_0_20px_rgba(225,29,72,0.15)] animate-pulse'
            : 'bg-emerald-950/20 border-emerald-600/30'
        )}
      >
        <div className="flex items-center gap-3">
          <div
            className={cn(
              'h-10 w-10 rounded-lg flex items-center justify-center shrink-0',
              status.active ? 'bg-rose-600 text-white shadow-lg shadow-rose-600/30' : 'bg-emerald-600 text-white'
            )}
          >
            {status.active ? <Flame className="h-6 w-6 animate-bounce" /> : <ShieldCheck className="h-6 w-6" />}
          </div>
          <div>
            <div className="flex items-center gap-2">
              <span className="font-bold text-sm tracking-wide text-foreground">
                {status.active ? 'TARMOQDA XAOS JARAYONI FAOL!' : 'TARMOQ HOLATI BARQAROR'}
              </span>
              <Badge variant={status.active ? 'destructive' : 'outline'} className="text-[10px] px-2 py-0.5">
                {status.active ? `${status.active_count} ta buzilish faol` : 'Normal rejim'}
              </Badge>
            </div>
            <div className="text-xs text-muted-foreground mt-0.5">
              {status.active
                ? `Zararlangan kabellar: [${status.affected_links.join(', ') || 'mavjud emas'}]. Protokollar reconvergence holatida.`
                : 'Barcha kabellar va marshrutlash protokollari 100% normal holatda ishlamoqda.'}
            </div>
          </div>
        </div>

        {/* QIZIL FAVQULODDA TO'XTATISH TUGMASI */}
        <Button
          variant="destructive"
          size="sm"
          className="h-10 px-4 font-bold tracking-wide shadow-lg shadow-rose-600/20 hover:scale-[1.02] transition-transform shrink-0"
          onClick={handleEmergencyStop}
          disabled={actionLoading === 'emergency_stop'}
        >
          <StopCircle className="h-4 w-4 mr-2" />
          EMERGENCY STOP (Hammasini Tiklash)
        </Button>
      </div>

      {/* ─── 2. FAOL JARAYONLAR RO'YXATI (AGAR MAVJUD BO'LSA) ─── */}
      {status.active && status.active_jobs.length > 0 && (
        <Card className="p-3 border-amber-600/40 bg-amber-950/15 flex flex-col gap-2">
          <div className="flex items-center justify-between text-xs font-semibold text-amber-400">
            <span className="flex items-center gap-1.5">
              <Activity className="h-4 w-4 animate-spin text-amber-400" />
              Faol Xaos Jarayonlari ({status.active_jobs.length})
            </span>
            <span className="text-[11px] text-muted-foreground">Real-vaqt sinovi</span>
          </div>
          <div className="grid grid-cols-1 md:grid-cols-2 gap-2">
            {status.active_jobs.map((job) => (
              <div
                key={job.id}
                className="flex items-center justify-between p-2.5 rounded-lg border border-amber-500/20 bg-card/60 text-xs"
              >
                <div>
                  <div className="font-semibold text-foreground flex items-center gap-2">
                    {job.name}
                    <span className="text-[10px] text-muted-foreground">({job.id})</span>
                  </div>
                  <div className="text-[11px] text-muted-foreground mt-0.5">
                    Nishon: <span className="font-mono text-foreground">{job.targets.join(', ') || 'Butun tarmoq'}</span> | Davomiyligi:{' '}
                    {job.duration_s}s ({job.elapsed_s}s o'tdi)
                  </div>
                </div>
                <Button
                  size="xs"
                  variant="outline"
                  className="text-rose-400 border-rose-500/40 hover:bg-rose-950/40"
                  onClick={() => handleStopJob(job.id)}
                  disabled={actionLoading === job.id}
                >
                  To'xtatish
                </Button>
              </div>
            ))}
          </div>
        </Card>
      )}

      {/* ─── 3. 4 TA TAYYOR BUZG'UNCHILIK SSENARIYSI TUGMALARI (GRID 2x2) ─── */}
      <div>
        <div className="flex items-center justify-between mb-2">
          <div className="text-xs font-semibold uppercase tracking-wider text-muted-foreground flex items-center gap-1.5">
            <Flame className="h-3.5 w-3.5 text-rose-500" />
            Tayyor Buzg'unchilik Ssenariylari (Fault Injection Presets)
          </div>
          <div className="text-[11px] text-muted-foreground">
            Mavjud kabellar: {links.length} ta | Qurilmalar: {devices.length} ta
          </div>
        </div>

        <div className="grid grid-cols-1 md:grid-cols-2 gap-3">
          {/* PRESET 1: LINK FLAPPING */}
          <Card className="p-3.5 flex flex-col justify-between border-border/70 hover:border-amber-500/50 transition-all bg-card/50">
            <div>
              <div className="flex items-center justify-between mb-2">
                <div className="flex items-center gap-2">
                  <div className="p-1.5 rounded-md bg-amber-500/10 text-amber-400">
                    <Activity className="h-4 w-4" />
                  </div>
                  <span className="font-semibold text-xs text-foreground">1. Link Flapping (Tebranish)</span>
                </div>
                <Badge variant="outline" className="text-[10px] text-amber-400 border-amber-500/30">
                  Reconvergence
                </Badge>
              </div>
              <p className="text-[11.5px] text-muted-foreground leading-relaxed">
                Kabellarni har <b>{flapInterval}s</b> da navbatma-navbat uzib va tiklaydi. OSPF, BGP va STP protokollarining qayta
                marshrutlash tezligini sinaydi.
              </p>
              <div className="grid grid-cols-2 gap-2 mt-3 text-xs">
                <div>
                  <label className="text-[10.5px] text-muted-foreground">Interval (s):</label>
                  <Input
                    type="number"
                    step="0.5"
                    min="1"
                    max="10"
                    value={flapInterval}
                    onChange={(e) => setFlapInterval(parseFloat(e.target.value) || 2.5)}
                    className="h-7 text-xs mt-0.5"
                  />
                </div>
                <div>
                  <label className="text-[10.5px] text-muted-foreground">Davomiyligi (s):</label>
                  <Input
                    type="number"
                    step="5"
                    min="5"
                    max="120"
                    value={flapDuration}
                    onChange={(e) => setFlapDuration(parseFloat(e.target.value) || 30)}
                    className="h-7 text-xs mt-0.5"
                  />
                </div>
              </div>
            </div>
            <Button
              size="sm"
              variant="default"
              className="mt-3.5 w-full bg-amber-600 hover:bg-amber-700 text-white font-medium text-xs h-8"
              onClick={startFlapping}
              disabled={actionLoading === 'link_flapping'}
            >
              <Play className="h-3.5 w-3.5 mr-1.5" />
              Flapping Sinovini Boshlash
            </Button>
          </Card>

          {/* PRESET 2: LATENCY & JITTER SURGE */}
          <Card className="p-3.5 flex flex-col justify-between border-border/70 hover:border-orange-500/50 transition-all bg-card/50">
            <div>
              <div className="flex items-center justify-between mb-2">
                <div className="flex items-center gap-2">
                  <div className="p-1.5 rounded-md bg-orange-500/10 text-orange-400">
                    <Zap className="h-4 w-4" />
                  </div>
                  <span className="font-semibold text-xs text-foreground">2. Latency & Jitter Surge</span>
                </div>
                <Badge variant="outline" className="text-[10px] text-orange-400 border-orange-500/30">
                  Impairment
                </Badge>
              </div>
              <p className="text-[11.5px] text-muted-foreground leading-relaxed">
                To'satdan yuqori kechikish (+{surgeDelay}ms) va paket yo'qotilishini ({surgeLoss}%) yuborish. VoIP va Video oqimlar
                sifatini buzadi.
              </p>
              <div className="grid grid-cols-3 gap-2 mt-3 text-xs">
                <div>
                  <label className="text-[10.5px] text-muted-foreground">Kechikish (+ms):</label>
                  <Input
                    type="number"
                    step="10"
                    min="10"
                    max="500"
                    value={surgeDelay}
                    onChange={(e) => setSurgeDelay(parseFloat(e.target.value) || 100)}
                    className="h-7 text-xs mt-0.5"
                  />
                </div>
                <div>
                  <label className="text-[10.5px] text-muted-foreground">Yo'qotish (%):</label>
                  <Input
                    type="number"
                    step="5"
                    min="1"
                    max="90"
                    value={surgeLoss}
                    onChange={(e) => setSurgeLoss(parseFloat(e.target.value) || 25)}
                    className="h-7 text-xs mt-0.5"
                  />
                </div>
                <div>
                  <label className="text-[10.5px] text-muted-foreground">Muddati (s):</label>
                  <Input
                    type="number"
                    step="5"
                    min="5"
                    max="60"
                    value={surgeDuration}
                    onChange={(e) => setSurgeDuration(parseFloat(e.target.value) || 20)}
                    className="h-7 text-xs mt-0.5"
                  />
                </div>
              </div>
            </div>
            <Button
              size="sm"
              variant="default"
              className="mt-3.5 w-full bg-orange-600 hover:bg-orange-700 text-white font-medium text-xs h-8"
              onClick={startSurge}
              disabled={actionLoading === 'latency_jitter_surge'}
            >
              <Play className="h-3.5 w-3.5 mr-1.5" />
              Surge Portlashini Yuborish
            </Button>
          </Card>

          {/* PRESET 3: SPLIT-BRAIN PARTITION */}
          <Card className="p-3.5 flex flex-col justify-between border-border/70 hover:border-rose-500/50 transition-all bg-card/50">
            <div>
              <div className="flex items-center justify-between mb-2">
                <div className="flex items-center gap-2">
                  <div className="p-1.5 rounded-md bg-rose-500/10 text-rose-400">
                    <Scissors className="h-4 w-4" />
                  </div>
                  <span className="font-semibold text-xs text-foreground">3. Split-Brain Partition</span>
                </div>
                <Badge variant="outline" className="text-[10px] text-rose-400 border-rose-500/30">
                  Critical
                </Badge>
              </div>
              <p className="text-[11.5px] text-muted-foreground leading-relaxed">
                Tarmoqni ikkita ajralgan orolga bo'ladi. Barcha chegara kabellarini kesib, VRRP Dual Master va BGP marshrutlar
                uzilishini keltirib chiqaradi.
              </p>
              <div className="grid grid-cols-2 gap-2 mt-3 text-xs">
                <div>
                  <label className="text-[10.5px] text-muted-foreground">Davomiyligi (s):</label>
                  <Input
                    type="number"
                    step="5"
                    min="5"
                    max="60"
                    value={splitDuration}
                    onChange={(e) => setSplitDuration(parseFloat(e.target.value) || 25)}
                    className="h-7 text-xs mt-0.5"
                  />
                </div>
                <div className="flex flex-col justify-end">
                  <span className="text-[10px] text-muted-foreground pb-1">
                    Ajratuvchi kabellar avtomatik hisoblanadi.
                  </span>
                </div>
              </div>
            </div>
            <Button
              size="sm"
              variant="default"
              className="mt-3.5 w-full bg-rose-600 hover:bg-rose-700 text-white font-medium text-xs h-8"
              onClick={startSplitBrain}
              disabled={actionLoading === 'split_brain_partition'}
            >
              <Scissors className="h-3.5 w-3.5 mr-1.5" />
              Orollarga Ajratish (Split)
            </Button>
          </Card>

          {/* PRESET 4: RANDOM CHAOS STORM */}
          <Card className="p-3.5 flex flex-col justify-between border-border/70 hover:border-red-500/50 transition-all bg-card/50">
            <div>
              <div className="flex items-center justify-between mb-2">
                <div className="flex items-center gap-2">
                  <div className="p-1.5 rounded-md bg-red-500/10 text-red-500">
                    <Flame className="h-4 w-4" />
                  </div>
                  <span className="font-semibold text-xs text-foreground">4. Chaos Monkey Storm</span>
                </div>
                <Badge variant="outline" className="text-[10px] text-red-400 border-red-500/30">
                  Chaos Monkey
                </Badge>
              </div>
              <p className="text-[11.5px] text-muted-foreground leading-relaxed">
                Tasodifiy kabellar va portlarda navbatma-navbat uzilishlar, kechikishlar va paket bo'g'ilishlarini yuzaga keltiradi.
              </p>
              <div className="grid grid-cols-2 gap-2 mt-3 text-xs">
                <div>
                  <label className="text-[10.5px] text-muted-foreground">Zarba oraliqlari (s):</label>
                  <Input
                    type="number"
                    step="1"
                    min="1"
                    max="10"
                    value={stormInterval}
                    onChange={(e) => setStormInterval(parseFloat(e.target.value) || 3.0)}
                    className="h-7 text-xs mt-0.5"
                  />
                </div>
                <div>
                  <label className="text-[10.5px] text-muted-foreground">Bo'ron muddati (s):</label>
                  <Input
                    type="number"
                    step="5"
                    min="10"
                    max="90"
                    value={stormDuration}
                    onChange={(e) => setStormDuration(parseFloat(e.target.value) || 30)}
                    className="h-7 text-xs mt-0.5"
                  />
                </div>
              </div>
            </div>
            <Button
              size="sm"
              variant="default"
              className="mt-3.5 w-full bg-red-700 hover:bg-red-800 text-white font-medium text-xs h-8"
              onClick={startStorm}
              disabled={actionLoading === 'random_chaos_storm'}
            >
              <Flame className="h-3.5 w-3.5 mr-1.5" />
              Xaos Bo'ronini Boshlash
            </Button>
          </Card>
        </div>
      </div>

      {/* ─── 4. REAL-VAQT HODISALAR LENTASI (CHAOS EVENTS TIMELINE) ─── */}
      <div className="flex-1 min-h-[220px] flex flex-col rounded-xl border border-border/60 bg-card/40 overflow-hidden">
        <div className="flex items-center justify-between border-b border-border/50 px-3 py-2 bg-card/60">
          <div className="flex items-center gap-2">
            <Clock className="h-4 w-4 text-cyan-400" />
            <span className="font-semibold text-xs text-foreground">Real-vaqt Xaos Voqealari Lentasi (Events Timeline)</span>
            <Badge variant="outline" className="text-[10px] px-1.5">
              {status.events.length} ta voqea
            </Badge>
          </div>
          <div className="flex items-center gap-2">
            <Button size="xs" variant="ghost" onClick={fetchStatus} title="Yangilash">
              <RefreshCw className="h-3 w-3" />
            </Button>
          </div>
        </div>

        <div className="flex-1 overflow-y-auto p-2 font-mono text-[11px] space-y-1">
          {status.events.length === 0 ? (
            <div className="text-center py-8 text-muted-foreground">
              Hozircha xaos voqealari yo'q. Yuqoridagi ssenariylardan birini ishga tushiring.
            </div>
          ) : (
            status.events.map((ev) => (
              <div
                key={ev.id}
                className={cn(
                  'flex items-start gap-2.5 p-1.5 rounded-md border transition-colors',
                  ev.severity === 'error' && 'border-rose-500/20 bg-rose-950/20 text-rose-200',
                  ev.severity === 'warn' && 'border-amber-500/20 bg-amber-950/20 text-amber-200',
                  ev.severity === 'ok' && 'border-emerald-500/20 bg-emerald-950/20 text-emerald-200',
                  ev.severity === 'info' && 'border-sky-500/20 bg-sky-950/20 text-sky-200'
                )}
              >
                <span className="text-[10px] text-muted-foreground shrink-0">{formatTime(ev.timestamp)}</span>
                <Badge
                  variant="outline"
                  className={cn(
                    'text-[9px] px-1 py-0 uppercase shrink-0 font-bold',
                    ev.severity === 'error' && 'border-rose-500 text-rose-400',
                    ev.severity === 'warn' && 'border-amber-500 text-amber-400',
                    ev.severity === 'ok' && 'border-emerald-500 text-emerald-400',
                    ev.severity === 'info' && 'border-sky-500 text-sky-400'
                  )}
                >
                  {ev.type}
                </Badge>
                <span className="text-[10px] font-semibold text-muted-foreground shrink-0">[{ev.target}]</span>
                <span className="text-foreground/90 flex-1 break-words">{ev.message}</span>
              </div>
            ))
          )}
        </div>
      </div>
    </div>
  )

  if (!win) {
    return (
      <div className="glass flex h-full min-h-0 flex-1 flex-col overflow-hidden rounded-xl shadow-lg">
        <div className="flex items-center gap-2.5 border-b border-border/50 px-4 py-2.5 bg-card/25 shrink-0">
          <Flame className="h-5 w-5 text-rose-500 animate-pulse" />
          <div>
            <div className="text-xs font-semibold text-foreground">Network Chaos Engineering & Resilience Studio</div>
            <div className="text-[10.5px] text-muted-foreground">
              Chaos Monkey, Link Flapping, Latency Surges va Split-Brain Fault Injection
            </div>
          </div>
        </div>
        {bodyContent}
      </div>
    )
  }

  return (
    <WindowFrame
      win={win}
      icon={<Flame className="h-5 w-5 text-rose-500 animate-pulse" />}
      title="Chaos Monkey Studio"
      sub="Network Chaos Engineering, Link Flapping & Resilience Testing"
    >
      {bodyContent}
    </WindowFrame>
  )
}
