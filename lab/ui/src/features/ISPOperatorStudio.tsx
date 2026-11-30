/**
 * NetLab ISP Operator Studio & City-Scale NOC Command Center
 * 
 * - Massive scale (64–128 nodes) Toshkent Shahar Tarmoq Yadrosi & Yevroosiyo Tier-1 Magistrali
 * - Live Traffic Heatmap & Congestion Matrix (Green <60%, Amber 60-85%, Red pulsing >85%)
 * - 5 hands-on real-world ISP missions with step-by-step instructions, CLI open, automated grading & feedback
 * - Live Threat & Disaster Injectors: Subsea Cut, BGP Route Hijack, 100G DDoS, RPKI ROV, BGP RTBH Blackhole
 */

import React, { useState, useEffect, useMemo } from 'react'
import {
  Activity,
  Award,
  CheckCircle2,
  ChevronRight,
  Compass,
  Download,
  Flame,
  Network,
  Radio,
  RefreshCw,
  ShieldCheck,
  Terminal,
  XCircle,
} from 'lucide-react'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { toast } from '@/components/ui/toast'
import { api, formatApiError } from '@/lib/api'
import {
  useStore,
  loadProject,
  openWin,
  type Win,
} from '@/lib/store'
import {
  TASHKENT_DISTRICTS,
  SAMPLE_ISP_TELEMETRY,
  ISP_PRACTICAL_MISSIONS,
  THREAT_INJECTORS,
  getLinkCongestionColor,
  verifyIspMissionClient,
  type TashkentDistrict,
  type IspLinkTelemetry,
  type IspMission,
  type MissionVerifyResult,
  type ThreatInjector,
  getTashkentCity64Blueprint,
  getEurasiaTier1Blueprint,
} from '@/lib/geo'
import { cn } from '@/lib/utils'
import { WindowFrame } from './WindowFrame'

interface ISPOperatorStudioProps {
  win?: Win
}

type StudioViewMode = 'tashkent_city' | 'eurasia_tier1'

export function ISPOperatorStudio({ win }: ISPOperatorStudioProps) {
  const project = useStore((s) => s.project)
  const [viewMode, setViewMode] = useState<StudioViewMode>('tashkent_city')
  const [selectedDistrict, setSelectedDistrict] = useState<TashkentDistrict | null>(TASHKENT_DISTRICTS.mirobod)
  const [activeMissions] = useState<IspMission[]>(ISP_PRACTICAL_MISSIONS)
  const [selectedMission, setSelectedMission] = useState<IspMission>(ISP_PRACTICAL_MISSIONS[0])
  const [missionLang, setMissionLang] = useState<'uz' | 'en'>('uz')
  const [verifying, setVerifying] = useState(false)
  const [verifyResult, setVerifyResult] = useState<MissionVerifyResult | null>(null)
  const [telemetryLinks, setTelemetryLinks] = useState<IspLinkTelemetry[]>(SAMPLE_ISP_TELEMETRY)
  const [threats, setThreats] = useState<ThreatInjector[]>(THREAT_INJECTORS)
  const [linkFilter, setLinkFilter] = useState<'all' | 'critical' | 'congested' | 'normal'>('all')
  const [searchFilter, setSearchFilter] = useState('')
  const [isLiveTelemetry, setIsLiveTelemetry] = useState(true)

  // Polling Real-time Telemetry from Backend with fallback
  useEffect(() => {
    let timer: any = null
    const fetchTelemetry = async () => {
      try {
        const res = await api.get<{ ok: boolean; links: IspLinkTelemetry[] }>('/api/geo/scale/telemetry')
        if (res && res.links && res.links.length > 0) {
          setTelemetryLinks(res.links)
        }
      } catch {
        // Fallback: apply subtle dynamic variance to sample telemetry
        setTelemetryLinks((prev) =>
          prev.map((l) => {
            if (l.status === 'severed') return l
            const isDdosActive = threats.find((t) => t.id === 'ddos_100g')?.active
            if (isDdosActive && l.id === 'link_uzt_kzt') {
              return { ...l, loadGbps: 9.8, utilPct: 98.0, status: 'critical', dropsPerSec: 1250 }
            }
            const jitter = (Math.random() - 0.5) * 0.4
            const newLoad = Math.max(0.1, Math.min(l.capacityGbps, +(l.loadGbps + jitter).toFixed(2)))
            const newUtil = +((newLoad / l.capacityGbps) * 100).toFixed(1)
            const newStatus =
              newUtil >= 85 ? 'critical' : newUtil >= 60 ? 'congested' : 'normal'
            return {
              ...l,
              loadGbps: newLoad,
              utilPct: newUtil,
              status: newStatus as any,
            }
          })
        )
      }
    }

    if (isLiveTelemetry) {
      fetchTelemetry()
      timer = setInterval(fetchTelemetry, 2500)
    }
    return () => {
      if (timer) clearInterval(timer)
    }
  }, [isLiveTelemetry, threats])

  // Threat & Disaster Injection Handler
  const handleToggleThreat = async (threatId: string) => {
    const threat = threats.find((t) => t.id === threatId)
    if (!threat) return

    const newActive = !threat.active
    setThreats((prev) =>
      prev.map((t) => (t.id === threatId ? { ...t, active: newActive } : t))
    )

    // Notify backend
    try {
      await api.post('/api/geo/attack/inject', {
        attack_type: threatId,
        active: newActive,
      })
    } catch {
      // Offline fallback handling
    }

    if (newActive) {
      toast(`🚨 TIZIM OGOHLANTIRISHI: ${threat.uzTitle} faollashtirildi!`, 'warn')
      if (threatId === 'ddos_100g') {
        setTelemetryLinks((prev) =>
          prev.map((l) =>
            l.id === 'link_uzt_kzt'
              ? { ...l, loadGbps: 9.85, utilPct: 98.5, status: 'critical', dropsPerSec: 1450 }
              : l
          )
        )
      } else if (threatId === 'subsea_sever') {
        setTelemetryLinks((prev) =>
          prev.map((l) =>
            l.id === 'link_seamewe5_redsea'
              ? { ...l, loadGbps: 0, utilPct: 0, status: 'severed', dropsPerSec: 0, rttMs: 320 }
              : l
          )
        )
      } else if (threatId === 'rtbh_blackhole') {
        setTelemetryLinks((prev) =>
          prev.map((l) =>
            l.id === 'link_uzt_kzt'
              ? { ...l, loadGbps: 4.2, utilPct: 42.0, status: 'normal', dropsPerSec: 0 }
              : l
          )
        )
      }
    } else {
      toast(`✅ ${threat.title} zararsizlantirildi. Normal holat tiklandi.`, 'ok')
      if (threatId === 'subsea_sever') {
        setTelemetryLinks((prev) =>
          prev.map((l) =>
            l.id === 'link_seamewe5_redsea'
              ? { ...l, loadGbps: 34.5, utilPct: 86.25, status: 'critical', rttMs: 112.5 }
              : l
          )
        )
      }
    }
  }

  // Reset All Threats
  const handleResetThreats = async () => {
    setThreats((prev) => prev.map((t) => ({ ...t, active: false })))
    setTelemetryLinks(SAMPLE_ISP_TELEMETRY)
    try {
      await api.post('/api/geo/attack/reset', {})
    } catch {}
    toast('Barcha tahdid va falokat simulyatsiyalari to\'xtatildi.', 'ok')
  }

  // Automated Mission Verification & Grading
  const handleVerifyMission = async () => {
    setVerifying(true)
    setVerifyResult(null)

    try {
      // Call backend automated grader endpoint
      const res = await api.post<MissionVerifyResult>(`/api/geo/missions/${selectedMission.id}/verify`, {
        mission_id: selectedMission.id,
      })
      if (res && res.score !== undefined) {
        setVerifyResult(res)
        toast(`Tekshiruv yakunlandi: Natija ${res.score}% (${res.passed ? "Muvaffaqiyatli" : "Qayta sinab ko'ring"})`, res.passed ? 'ok' : 'warn')
        setVerifying(false)
        return
      }
    } catch {
      // Fallback: client-side test engine evaluation
      setTimeout(() => {
        const result = verifyIspMissionClient(selectedMission.id, project)
        setVerifyResult(result)
        toast(`Tekshiruv yakunlandi: Natija ${result.score}% (${result.passed ? "Muvaffaqiyatli" : "Qayta sinab ko'ring"})`, result.passed ? 'ok' : 'warn')
        setVerifying(false)
      }, 700)
    }
  }

  // Open Router CLI in NetLab Window
  const handleOpenRouterCli = (routerName: string) => {
    openWin('device', routerName, { tab: 'cli', w: 820, h: 540 })
    toast(`Tizim: ${routerName} marshrutizatori CLI konsoli ochildi`, 'info')
  }

  // Load Topology into Active NetLab Project
  const handleLoadTopology = async (mode: StudioViewMode) => {
    try {
      if (mode === 'tashkent_city') {
        const bp = getTashkentCity64Blueprint()
        loadProject(bp)
        toast("Toshkent Shahar Tarmoq Yadrosi (64 nodes) kanvasga yuklandi!", 'ok')
      } else {
        const bp = getEurasiaTier1Blueprint()
        loadProject(bp)
        toast("Yevroosiyo va Global Tier-1 (128 nodes) kanvasga yuklandi!", 'ok')
      }
    } catch (e: unknown) {
      toast(`Yuklashda xato: ${formatApiError(e)}`, 'error')
    }
  }

  // Filtered links
  const filteredLinks = useMemo(() => {
    return telemetryLinks.filter((link) => {
      if (linkFilter === 'critical' && link.status !== 'critical' && link.status !== 'severed') return false
      if (linkFilter === 'congested' && link.status !== 'congested') return false
      if (linkFilter === 'normal' && link.status !== 'normal') return false
      if (searchFilter.trim()) {
        const s = searchFilter.toLowerCase()
        return (
          link.name.toLowerCase().includes(s) ||
          link.sourceName.toLowerCase().includes(s) ||
          link.targetName.toLowerCase().includes(s) ||
          link.id.toLowerCase().includes(s)
        )
      }
      return true
    })
  }, [telemetryLinks, linkFilter, searchFilter])

  // Aggregated Stats
  const stats = useMemo(() => {
    let totalCap = 0
    let totalLoad = 0
    let criticalCount = 0
    let congestedCount = 0
    for (const l of telemetryLinks) {
      totalCap += l.capacityGbps
      totalLoad += l.loadGbps
      if (l.status === 'critical' || l.status === 'severed') criticalCount++
      else if (l.status === 'congested') congestedCount++
    }
    const avgUtil = totalCap > 0 ? (totalLoad / totalCap) * 100 : 0
    return {
      totalCap: totalCap.toFixed(1),
      totalLoad: totalLoad.toFixed(1),
      avgUtil: avgUtil.toFixed(1),
      criticalCount,
      congestedCount,
      activeThreats: threats.filter((t) => t.active).length,
    }
  }, [telemetryLinks, threats])

  const bodyContent = (
    <div className="flex h-full w-full flex-col overflow-hidden bg-slate-950 text-slate-100 select-none">
      {/* ─── YUQORI ASOSIY BOSHQARUV PANELI (HEADER) ─── */}
      <div className="flex flex-wrap items-center justify-between gap-3 border-b border-slate-800/80 bg-slate-900/90 px-4 py-2.5 backdrop-blur shrink-0">
        <div className="flex items-center gap-3">
          <div className="flex h-9 w-9 items-center justify-center rounded-lg bg-cyan-600/20 border border-cyan-500/40 text-cyan-400 shadow-sm shadow-cyan-950">
            <Radio className="h-5 w-5 animate-pulse" />
          </div>
          <div>
            <div className="flex items-center gap-2">
              <h1 className="text-sm font-bold tracking-tight text-white flex items-center gap-1.5">
                ISP Operator & City-Scale NOC Studio
              </h1>
              <Badge variant="outline" className="text-[10px] font-mono border-cyan-500/40 bg-cyan-950/40 text-cyan-300">
                Tier-1 / IXP Core
              </Badge>
            </div>
            <p className="text-[11px] text-slate-400">
              Shahar miqyosidagi optik magistral, BGP marshrutlash muhandisligi va real amaliy sinovlar
            </p>
          </div>
        </div>

        {/* ─── VIEW SWITCHER: TASHKENT 64 vs EURASIA 128 ─── */}
        <div className="flex items-center gap-1 rounded-lg bg-slate-950/80 p-1 border border-slate-800">
          <button
            onClick={() => setViewMode('tashkent_city')}
            className={cn(
              'flex items-center gap-1.5 rounded-md px-3 py-1.5 text-xs font-semibold transition-all',
              viewMode === 'tashkent_city'
                ? 'bg-cyan-600 text-white shadow-md shadow-cyan-900/50'
                : 'text-slate-400 hover:text-white'
            )}
          >
            <span>🏙️ Toshkent Shahar Yadrosi (64 nodes)</span>
          </button>
          <button
            onClick={() => setViewMode('eurasia_tier1')}
            className={cn(
              'flex items-center gap-1.5 rounded-md px-3 py-1.5 text-xs font-semibold transition-all',
              viewMode === 'eurasia_tier1'
                ? 'bg-indigo-600 text-white shadow-md shadow-indigo-900/50'
                : 'text-slate-400 hover:text-white'
            )}
          >
            <span>🌍 Yevroosiyo & Global Tier-1 (128 nodes)</span>
          </button>
        </div>

        {/* Tezkor Harakatlar */}
        <div className="flex items-center gap-2">
          <Button
            size="sm"
            variant="outline"
            className="h-8 text-xs gap-1.5 bg-slate-900 border-slate-700 hover:border-cyan-500 hover:text-cyan-400"
            onClick={() => handleLoadTopology(viewMode)}
            title="Ushbu massiv topologiyani NetLab Kanvasiga yuklash"
          >
            <Download className="h-3.5 w-3.5" />
            <span>Kanvasga Yuklash</span>
          </Button>

          <Button
            size="sm"
            variant="ghost"
            className={cn(
              'h-8 text-xs gap-1',
              isLiveTelemetry ? 'text-emerald-400 bg-emerald-950/30' : 'text-slate-400'
            )}
            onClick={() => setIsLiveTelemetry(!isLiveTelemetry)}
            title="Real vaqt telemetriyasi avtomatik yangilanishi"
          >
            <Activity className={cn('h-3.5 w-3.5', isLiveTelemetry && 'animate-spin-slow')} />
            <span>{isLiveTelemetry ? 'Jonli (Live)' : 'Pauzada'}</span>
          </Button>
        </div>
      </div>

      {/* ─── NOC KPI MONITORING PANEL (AGREGATLANGAN STATISTIKA) ─── */}
      <div className="grid grid-cols-2 sm:grid-cols-3 lg:grid-cols-6 gap-2 bg-slate-900/60 p-2.5 border-b border-slate-800 text-xs">
        <div className="rounded-md border border-slate-800 bg-slate-950/60 p-2">
          <div className="text-[10px] uppercase font-semibold text-slate-400">Jami O'tkazuvchanlik</div>
          <div className="mt-1 flex items-baseline gap-1 text-sm font-bold text-cyan-400 font-mono">
            {stats.totalLoad} <span className="text-[10px] text-slate-400">/ {stats.totalCap} Gbps</span>
          </div>
          <div className="text-[10px] text-slate-500">O'rtacha yuklanish: {stats.avgUtil}%</div>
        </div>

        <div className="rounded-md border border-slate-800 bg-slate-950/60 p-2">
          <div className="text-[10px] uppercase font-semibold text-slate-400">Toshkent DWDM Ring</div>
          <div className="mt-1 flex items-baseline gap-1 text-sm font-bold text-emerald-400 font-mono">
            11 / 11 <span className="text-[10px] text-slate-400">Tumanlar UP</span>
          </div>
          <div className="text-[10px] text-slate-500">Central 100G halqa to'liq barqaror</div>
        </div>

        <div className="rounded-md border border-slate-800 bg-slate-950/60 p-2">
          <div className="text-[10px] uppercase font-semibold text-slate-400">Tashkent-IX Peering</div>
          <div className="mt-1 flex items-baseline gap-1 text-sm font-bold text-amber-400 font-mono">
            8 / 8 <span className="text-[10px] text-slate-400">ISP BGP Seans</span>
          </div>
          <div className="text-[10px] text-slate-500">UzIX Peering LAN (195.158.1.0/24)</div>
        </div>

        <div className="rounded-md border border-slate-800 bg-slate-950/60 p-2">
          <div className="text-[10px] uppercase font-semibold text-slate-400">FTTH GPON Abonentlar</div>
          <div className="mt-1 flex items-baseline gap-1 text-sm font-bold text-indigo-400 font-mono">
            414,300 <span className="text-[10px] text-slate-400">Ulangan</span>
          </div>
          <div className="text-[10px] text-slate-500">38 ta OLT, 1:32 XGS-PON split</div>
        </div>

        <div className="rounded-md border border-slate-800 bg-slate-950/60 p-2">
          <div className="text-[10px] uppercase font-semibold text-slate-400">Tirbandlik Holati</div>
          <div className="mt-1 flex items-center gap-1.5 text-sm font-bold font-mono">
            {stats.criticalCount > 0 ? (
              <span className="text-rose-400 animate-pulse">{stats.criticalCount} Kritik (&gt;85%)</span>
            ) : (
              <span className="text-emerald-400">0 Kritik Link</span>
            )}
            <span className="text-slate-400 text-[10px]">· {stats.congestedCount} Tirband</span>
          </div>
          <div className="text-[10px] text-slate-500">Packet Loss Rate: 0.02%</div>
        </div>

        <div className="rounded-md border border-slate-800 bg-slate-950/60 p-2">
          <div className="text-[10px] uppercase font-semibold text-slate-400">Kiberhimoya / RPKI</div>
          <div className="mt-1 flex items-center gap-1.5 text-sm font-bold font-mono text-cyan-300">
            <ShieldCheck className="h-4 w-4 text-emerald-400" />
            <span>ROV Enforcing</span>
          </div>
          <div className="text-[10px] text-slate-500">
            {stats.activeThreats > 0 ? (
              <span className="text-rose-400 font-semibold">{stats.activeThreats} Tahdid FAOL!</span>
            ) : (
              <span className="text-emerald-400">Tahdidlar yo'q</span>
            )}
          </div>
        </div>
      </div>

      {/* ─── LIVE THREAT & DISASTER INJECTORS TOOLBAR ─── */}
      <div className="flex flex-wrap items-center justify-between gap-2 bg-slate-900/90 px-4 py-2 border-b border-slate-800 text-xs">
        <div className="flex items-center gap-2">
          <span className="text-[10px] uppercase font-bold tracking-wider text-rose-400 flex items-center gap-1">
            <Flame className="h-3.5 w-3.5 animate-pulse" />
            Tahdid & Falokat Injektorlari:
          </span>
          <div className="flex flex-wrap items-center gap-1.5">
            {threats.map((thr) => (
              <button
                key={thr.id}
                onClick={() => handleToggleThreat(thr.id)}
                className={cn(
                  'flex items-center gap-1 rounded px-2.5 py-1 text-xs font-medium border transition-all',
                  thr.active
                    ? 'bg-rose-950/80 border-rose-500 text-rose-200 shadow-sm shadow-rose-950 animate-pulse'
                    : 'bg-slate-950 border-slate-800 text-slate-300 hover:border-slate-700 hover:text-white'
                )}
                title={thr.description}
              >
                <span>{thr.icon}</span>
                <span>{thr.title}</span>
                {thr.active && <span className="ml-1 text-[10px] font-bold text-rose-400">● ON</span>}
              </button>
            ))}
          </div>
        </div>

        {stats.activeThreats > 0 && (
          <Button
            size="xs"
            variant="destructive"
            onClick={handleResetThreats}
            className="text-[11px] h-6 px-2"
          >
            Barcha Tahdidlarni To'xtatish
          </Button>
        )}
      </div>

      {/* ─── ASOSIY ISHCHI SAHNA (3 USTUNLI MOSLASHUVCHAN DASHBOARD) ─── */}
      <div className="flex flex-1 min-h-0 w-full overflow-hidden">
        {/* ─── CHAP VA O'RTA USTUN: VISUAL TOPOLOGIYA XARITASI VA CONGESTION MATRIX ─── */}
        <div className="flex flex-1 flex-col min-w-0 border-r border-slate-800 overflow-hidden">
          {/* Yuqori qism: Interaktiv SVG Yadro Diagrammasi */}
          <div className="relative flex-1 min-h-[300px] max-h-[50%] bg-slate-950/80 p-3 overflow-hidden border-b border-slate-800 flex flex-col">
            <div className="flex items-center justify-between text-xs text-slate-400 mb-2">
              <span className="font-semibold text-slate-300 flex items-center gap-1.5">
                <Compass className="h-3.5 w-3.5 text-cyan-400" />
                {viewMode === 'tashkent_city'
                  ? "Toshkent Shahar 11 Tuman DWDM Halqasi va UzIX Peering Xaritasi"
                  : "Yevroosiyo Tier-1 Magistrali va Suvosti Tolalar Xaritasi"}
              </span>
              <span className="text-[11px] text-slate-500">
                Tugunni bosing ➔ ma'lumotlarni ko'rish va CLI ochish
              </span>
            </div>

            {/* SVG Visualizer */}
            <div className="relative flex-1 w-full rounded-lg border border-slate-900 bg-gradient-to-b from-slate-950 to-slate-900/60 overflow-hidden flex items-center justify-center">
              {viewMode === 'tashkent_city' ? (
                /* ─── TASHKENT CITY 11 DISTRICTS DWDM RING SVG ─── */
                <svg viewBox="0 0 900 460" className="w-full h-full max-h-full">
                  <defs>
                    <filter id="glow-cyan" x="-20%" y="-20%" width="140%" height="140%">
                      <feGaussianBlur stdDeviation="3" result="blur" />
                      <feComposite in="SourceGraphic" in2="blur" operator="over" />
                    </filter>
                    <filter id="glow-emerald" x="-20%" y="-20%" width="140%" height="140%">
                      <feGaussianBlur stdDeviation="4" result="blur" />
                      <feComposite in="SourceGraphic" in2="blur" operator="over" />
                    </filter>
                  </defs>

                  {/* Fon: Tumanlar chegaralari & Grid */}
                  <circle cx="450" cy="220" r="170" fill="none" stroke="#1e293b" strokeWidth="1" strokeDasharray="4 4" />
                  <circle cx="450" cy="220" r="90" fill="none" stroke="#0f172a" strokeWidth="1" />

                  {/* Central DWDM 100G Halqa Chiziqlari (11 Tuman) */}
                  {Object.values(TASHKENT_DISTRICTS).map((d, i, arr) => {
                    const angle1 = (i / arr.length) * 2 * Math.PI - Math.PI / 2
                    const angle2 = ((i + 1) / arr.length) * 2 * Math.PI - Math.PI / 2
                    const r = 170
                    const x1 = 450 + r * Math.cos(angle1)
                    const y1 = 220 + r * Math.sin(angle1)
                    const x2 = 450 + r * Math.cos(angle2)
                    const y2 = 220 + r * Math.sin(angle2)

                    return (
                      <line
                        key={`ring_${d.id}`}
                        x1={x1}
                        y1={y1}
                        x2={x2}
                        y2={y2}
                        stroke="#06b6d4"
                        strokeWidth="2.5"
                        strokeOpacity="0.7"
                        strokeDasharray="6 2"
                      />
                    )
                  })}

                  {/* Markaziy UzIX Peering Hub (Yakkasaroy / Telehouse markazida) */}
                  <g transform="translate(450, 220)" className="cursor-pointer">
                    <circle r="44" fill="#0f172a" stroke="#10b981" strokeWidth="2" filter="url(#glow-emerald)" />
                    <circle r="36" fill="#134e4a" fillOpacity="0.4" />
                    <text x="0" y="-8" textAnchor="middle" fill="#6ee7b7" fontSize="11" fontWeight="bold">
                      Tashkent-IX
                    </text>
                    <text x="0" y="8" textAnchor="middle" fill="#99f6e4" fontSize="9" fontFamily="monospace">
                      UzIX 100G Peering
                    </text>
                    <text x="0" y="20" textAnchor="middle" fill="#cbd5e1" fontSize="8">
                      8 ISP · 450 Prefiks
                    </text>
                  </g>

                  {/* 11 Tuman DWDM Tugunlari (Aylana bo'ylab) */}
                  {Object.values(TASHKENT_DISTRICTS).map((d, i, arr) => {
                    const angle = (i / arr.length) * 2 * Math.PI - Math.PI / 2
                    const r = 170
                    const x = 450 + r * Math.cos(angle)
                    const y = 220 + r * Math.sin(angle)
                    const isSelected = selectedDistrict?.id === d.id

                    return (
                      <g
                        key={d.id}
                        transform={`translate(${x}, ${y})`}
                        className="cursor-pointer group"
                        onClick={() => setSelectedDistrict(d)}
                      >
                        {/* Peering markaziga chiziq */}
                        <line x1="0" y1="0" x2={450 - x} y2={220 - y} stroke="#334155" strokeWidth="1" strokeDasharray="2 3" />

                        {/* Pulsatsiya halqasi */}
                        <circle r={isSelected ? '24' : '18'} fill="none" stroke={d.color} strokeWidth="1.5" strokeOpacity="0.4" className="animate-ping" />

                        {/* Asosiy Tugun Pod */}
                        <circle
                          r={isSelected ? '16' : '12'}
                          fill="#0f172a"
                          stroke={d.color}
                          strokeWidth={isSelected ? '3' : '2'}
                          filter="url(#glow-cyan)"
                        />
                        <circle r="5" fill={d.color} />

                        {/* Tuman Nomi & Metrikalar */}
                        <g transform={`translate(${Math.cos(angle) * 32}, ${Math.sin(angle) * 16})`}>
                          <rect
                            x="-45"
                            y="-11"
                            width="90"
                            height="22"
                            rx="4"
                            fill="#020617"
                            fillOpacity="0.9"
                            stroke={isSelected ? '#38bdf8' : '#1e293b'}
                            strokeWidth="1"
                          />
                          <text x="0" y="-1" textAnchor="middle" fill="#f8fafc" fontSize="9" fontWeight="bold">
                            {d.name}
                          </text>
                          <text x="0" y="8" textAnchor="middle" fill="#94a3b8" fontSize="7" fontFamily="monospace">
                            {d.oltCount} OLT · {(d.gponSubscribers / 1000).toFixed(1)}k FTTH
                          </text>
                        </g>
                      </g>
                    )
                  })}
                </svg>
              ) : (
                /* ─── EURASIA TIER-1 GLOBAL HUBS SVG ─── */
                <svg viewBox="0 0 900 460" className="w-full h-full max-h-full">
                  {/* Global Hubs Connections */}
                  <g className="core-trunks">
                    <line x1="420" y1="210" x2="480" y2="190" stroke="#10b981" strokeWidth="2.5" />
                    <line x1="420" y1="210" x2="280" y2="120" stroke="#06b6d4" strokeWidth="2" strokeDasharray="4 2" />
                    <line x1="280" y1="120" x2="200" y2="140" stroke="#06b6d4" strokeWidth="3" />
                    <line x1="200" y1="140" x2="160" y2="130" stroke="#3b82f6" strokeWidth="3" />
                    <line x1="160" y1="130" x2="80" y2="160" stroke="#f43f5e" strokeWidth="3" strokeDasharray="6 2" />
                    <line x1="420" y1="210" x2="680" y2="170" stroke="#eab308" strokeWidth="2" />
                    <line x1="680" y1="170" x2="780" y2="200" stroke="#a855f7" strokeWidth="2.5" />
                  </g>

                  {/* Hub Pods */}
                  {[
                    { id: 'tashkent', name: 'Tashkent (AS28513)', x: 420, y: 210, color: '#10b981', tier: 'Hub' },
                    { id: 'almaty', name: 'Almaty (AS9198)', x: 480, y: 190, color: '#38bdf8', tier: 'KazIX' },
                    { id: 'moscow', name: 'Moscow (AS12389)', x: 280, y: 120, color: '#f43f5e', tier: 'MSK-IX' },
                    { id: 'frankfurt', name: 'Frankfurt (DE-CIX)', x: 200, y: 140, color: '#06b6d4', tier: 'Tier-1' },
                    { id: 'london', name: 'London (LINX)', x: 160, y: 130, color: '#38bdf8', tier: 'Tier-1' },
                    { id: 'new_york', name: 'New York (NYIIX)', x: 80, y: 160, color: '#f59e0b', tier: 'Tier-1' },
                    { id: 'beijing', name: 'Beijing (AS4134)', x: 680, y: 170, color: '#ef4444', tier: 'CHN-IX' },
                    { id: 'tokyo', name: 'Tokyo (JPIX)', x: 780, y: 200, color: '#a855f7', tier: 'Tier-1' },
                  ].map((hub) => (
                    <g key={hub.id} transform={`translate(${hub.x}, ${hub.y})`} className="cursor-pointer">
                      <circle r="16" fill="none" stroke={hub.color} strokeWidth="1.2" className="animate-ping" strokeOpacity="0.4" />
                      <circle r="9" fill="#0f172a" stroke={hub.color} strokeWidth="2" />
                      <circle r="3.5" fill={hub.color} />
                      <text x="0" y="20" textAnchor="middle" fill="#e2e8f0" fontSize="9" fontWeight="bold">
                        {hub.name}
                      </text>
                      <text x="0" y="29" textAnchor="middle" fill="#94a3b8" fontSize="7">
                        {hub.tier}
                      </text>
                    </g>
                  ))}
                </svg>
              )}
            </div>
          </div>

          {/* ─── PASTKI QISM: LIVE TRAFFIC HEATMAP & CONGESTION MATRIX ─── */}
          <div className="flex-1 flex flex-col min-h-0 bg-slate-950 p-3 overflow-hidden">
            <div className="flex flex-wrap items-center justify-between gap-2 mb-2 shrink-0">
              <div className="flex items-center gap-2">
                <span className="text-xs font-bold text-slate-200 flex items-center gap-1.5">
                  <Activity className="h-4 w-4 text-cyan-400" />
                  Live Traffic Heatmap & Congestion Matrix
                </span>
                <span className="text-[10px] text-slate-500 font-mono">
                  ({filteredLinks.length} / {telemetryLinks.length} Faol Magistral Link)
                </span>
              </div>

              {/* Status Filterlari */}
              <div className="flex items-center gap-1">
                <Input
                  placeholder="Link qidirish..."
                  value={searchFilter}
                  onChange={(e) => setSearchFilter(e.target.value)}
                  className="h-6 w-32 px-2 text-[11px] bg-slate-900 border-slate-800"
                />
                <button
                  onClick={() => setLinkFilter('all')}
                  className={cn(
                    'rounded px-2 py-0.5 text-[10px] font-medium border transition-colors',
                    linkFilter === 'all'
                      ? 'bg-slate-800 text-white border-slate-700'
                      : 'text-slate-400 border-transparent hover:text-white'
                  )}
                >
                  Barchasi
                </button>
                <button
                  onClick={() => setLinkFilter('critical')}
                  className={cn(
                    'rounded px-2 py-0.5 text-[10px] font-medium border transition-colors',
                    linkFilter === 'critical'
                      ? 'bg-rose-950/80 text-rose-300 border-rose-500'
                      : 'text-slate-400 border-transparent hover:text-rose-400'
                  )}
                >
                  Kritik (&gt;85%)
                </button>
                <button
                  onClick={() => setLinkFilter('congested')}
                  className={cn(
                    'rounded px-2 py-0.5 text-[10px] font-medium border transition-colors',
                    linkFilter === 'congested'
                      ? 'bg-amber-950/80 text-amber-300 border-amber-500'
                      : 'text-slate-400 border-transparent hover:text-amber-400'
                  )}
                >
                  Tirband (60-85%)
                </button>
                <button
                  onClick={() => setLinkFilter('normal')}
                  className={cn(
                    'rounded px-2 py-0.5 text-[10px] font-medium border transition-colors',
                    linkFilter === 'normal'
                      ? 'bg-emerald-950/80 text-emerald-300 border-emerald-500'
                      : 'text-slate-400 border-transparent hover:text-emerald-400'
                  )}
                >
                  Normal (&lt;60%)
                </button>
              </div>
            </div>

            {/* Linklar Jadvali va Capacity Meters */}
            <div className="flex-1 min-h-0 overflow-y-auto no-scrollbar rounded-lg border border-slate-800 bg-slate-900/40">
              <table className="w-full border-collapse text-left text-xs">
                <thead className="sticky top-0 bg-slate-900 border-b border-slate-800 text-[10px] font-bold uppercase tracking-wider text-slate-400">
                  <tr>
                    <th className="py-1.5 px-3">Magistral Link Nomi</th>
                    <th className="py-1.5 px-3">Manba ➔ Nishon</th>
                    <th className="py-1.5 px-3">O'tkazuvchanlik Metri (Load / Cap)</th>
                    <th className="py-1.5 px-3 text-right">Yuklanish (%)</th>
                    <th className="py-1.5 px-3 text-right">RTT</th>
                    <th className="py-1.5 px-3 text-right">Paket Yo'qotish</th>
                    <th className="py-1.5 px-3 text-center">Holat</th>
                  </tr>
                </thead>
                <tbody className="divide-y divide-slate-800/60 font-mono text-[11px]">
                  {filteredLinks.map((link) => {
                    const style = getLinkCongestionColor(link.utilPct, link.status)

                    return (
                      <tr key={link.id} className="hover:bg-slate-800/40 transition-colors">
                        <td className="py-2 px-3 font-semibold text-slate-200">
                          {link.name}
                        </td>
                        <td className="py-2 px-3 text-slate-400 font-sans text-xs">
                          {link.sourceName} <span className="text-cyan-500">➔</span> {link.targetName}
                        </td>
                        <td className="py-2 px-3">
                          <div className="flex items-center gap-2">
                            <div className="flex-1 h-2 rounded-full bg-slate-800 overflow-hidden">
                              <div
                                className={cn('h-full transition-all duration-500', style.bgColor, style.isPulsing && 'animate-pulse')}
                                style={{ width: `${Math.min(100, link.utilPct)}%` }}
                              />
                            </div>
                            <span className="text-[10px] text-slate-300 whitespace-nowrap">
                              {link.loadGbps} / {link.capacityGbps} Gbps
                            </span>
                          </div>
                        </td>
                        <td className="py-2 px-3 text-right font-bold">
                          <span className={style.isPulsing ? 'text-rose-400 animate-pulse' : style.badgeColor}>
                            [{link.utilPct}%]
                          </span>
                        </td>
                        <td className="py-2 px-3 text-right text-slate-300">
                          {link.rttMs} ms
                        </td>
                        <td className="py-2 px-3 text-right text-slate-300">
                          {link.dropsPerSec > 0 ? (
                            <span className="text-rose-400">{link.dropsPerSec} pps</span>
                          ) : (
                            <span className="text-slate-500">0</span>
                          )}
                        </td>
                        <td className="py-2 px-3 text-center">
                          <span className={cn('inline-block rounded px-1.5 py-0.5 text-[9px] font-bold border uppercase', style.badgeColor, style.isPulsing && 'animate-pulse')}>
                            {style.label}
                          </span>
                        </td>
                      </tr>
                    )
                  })}
                </tbody>
              </table>
            </div>
          </div>
        </div>

        {/* ─── O'NG USTUN: PRACTICAL MISSION DRAWER & GUIDED CHALLENGES ─── */}
        <div className="w-80 md:w-96 flex flex-col bg-slate-900/90 shrink-0 overflow-hidden">
          {/* Topshiriqlar Sarlavhasi */}
          <div className="flex items-center justify-between border-b border-slate-800 px-3.5 py-2.5">
            <div className="flex items-center gap-2">
              <Award className="h-4 w-4 text-amber-400" />
              <span className="text-xs font-bold text-slate-200">
                Amaliy ISP Topshiriqlari (5 Missions)
              </span>
            </div>
            {/* Til Switcher */}
            <div className="flex items-center gap-1 text-[10px] bg-slate-950 p-0.5 rounded border border-slate-800">
              <button
                onClick={() => setMissionLang('uz')}
                className={cn('px-1.5 py-0.5 rounded', missionLang === 'uz' ? 'bg-cyan-600 text-white font-bold' : 'text-slate-400')}
              >
                UZ
              </button>
              <button
                onClick={() => setMissionLang('en')}
                className={cn('px-1.5 py-0.5 rounded', missionLang === 'en' ? 'bg-cyan-600 text-white font-bold' : 'text-slate-400')}
              >
                EN
              </button>
            </div>
          </div>

          {/* 5 Topshiriq Tabs / Cards */}
          <div className="p-2 border-b border-slate-800 space-y-1 overflow-y-auto max-h-48 no-scrollbar shrink-0">
            {activeMissions.map((m) => {
              const isSelected = selectedMission.id === m.id
              return (
                <button
                  key={m.id}
                  onClick={() => {
                    setSelectedMission(m)
                    setVerifyResult(null)
                  }}
                  className={cn(
                    'w-full text-left rounded-md p-2 text-xs transition-all border flex items-center justify-between',
                    isSelected
                      ? 'bg-cyan-950/60 border-cyan-500/80 text-white shadow-sm'
                      : 'bg-slate-950/40 border-slate-800/80 text-slate-400 hover:border-slate-700 hover:text-slate-200'
                  )}
                >
                  <div className="min-w-0 flex-1">
                    <div className="flex items-center gap-1.5">
                      <span className="font-bold text-slate-200 truncate">
                        {missionLang === 'uz' ? m.uzTitle : m.title}
                      </span>
                    </div>
                    <div className="flex items-center gap-2 mt-0.5 text-[10px] text-slate-500 font-sans">
                      <span>{m.category}</span>
                      <span>·</span>
                      <span className="text-amber-400 font-medium capitalize">{m.difficulty}</span>
                    </div>
                  </div>
                  <ChevronRight className={cn('h-4 w-4 shrink-0 transition-transform', isSelected ? 'text-cyan-400 translate-x-0.5' : 'text-slate-600')} />
                </button>
              )
            })}
          </div>

          {/* Tanlangan Topshiriqning Bosqichma-bosqich Detallari */}
          <div className="flex-1 min-h-0 overflow-y-auto p-3 text-xs space-y-3 font-sans">
            <div>
              <div className="text-[10px] uppercase font-bold tracking-wider text-slate-400">
                Topshiriq Maqsadi
              </div>
              <p className="mt-1 text-slate-200 leading-relaxed bg-slate-950/60 p-2.5 rounded-lg border border-slate-800/80 text-[11px]">
                {missionLang === 'uz' ? selectedMission.objectiveUz : selectedMission.objectiveEn}
              </p>
            </div>

            {/* Qadamlar */}
            <div>
              <div className="text-[10px] uppercase font-bold tracking-wider text-slate-400 mb-1">
                Qadamlar va Ko'rsatmalar
              </div>
              <div className="space-y-1.5">
                {(missionLang === 'uz' ? selectedMission.stepsUz : selectedMission.stepsEn).map((step, sIdx) => (
                  <div key={sIdx} className="rounded border border-slate-800 bg-slate-950/40 p-2 text-[11px] text-slate-300">
                    {step}
                  </div>
                ))}
              </div>
            </div>

            {/* CLI Maslahatlar (Hints) */}
            <div>
              <div className="flex items-center justify-between text-[10px] uppercase font-bold tracking-wider text-slate-400 mb-1">
                <span>CLI Maslahatlar (FRR / vtysh)</span>
                <span className="font-mono text-cyan-400">Target: {selectedMission.targetRouter}</span>
              </div>
              <div className="rounded-lg border border-slate-800 bg-slate-950 p-2 font-mono text-[10px] text-emerald-400 space-y-0.5 overflow-x-auto">
                {selectedMission.cliHints.map((hint, hIdx) => (
                  <div key={hIdx} className="whitespace-nowrap">
                    {hint}
                  </div>
                ))}
              </div>
            </div>

            {/* Router CLI ochish tugmasi */}
            <Button
              size="sm"
              variant="outline"
              className="w-full gap-2 border-slate-700 bg-slate-900 hover:border-cyan-500 hover:text-cyan-400 text-xs"
              onClick={() => handleOpenRouterCli(selectedMission.targetRouter)}
            >
              <Terminal className="h-4 w-4 text-cyan-400" />
              <span>Router CLI ochish ({selectedMission.targetRouter})</span>
            </Button>

            {/* ─── 'TEKSHIRISH (VERIFY & GRADE)' TUGMASI ─── */}
            <div className="pt-2 border-t border-slate-800">
              <Button
                size="sm"
                className="w-full h-9 gap-2 bg-gradient-to-r from-emerald-600 to-teal-600 hover:from-emerald-500 hover:to-teal-500 text-white font-bold text-xs shadow-md shadow-emerald-950"
                onClick={handleVerifyMission}
                disabled={verifying}
              >
                {verifying ? (
                  <>
                    <RefreshCw className="h-4 w-4 animate-spin" />
                    <span>Tekshirilmoqda va baholanmoqda...</span>
                  </>
                ) : (
                  <>
                    <CheckCircle2 className="h-4 w-4" />
                    <span>Tekshirish (Verify & Grade)</span>
                  </>
                )}
              </Button>
            </div>

            {/* Natija va Baholash (Grade Score with Engineering Feedback) */}
            {verifyResult && (
              <div className="mt-3 rounded-lg border border-emerald-500/40 bg-emerald-950/20 p-3 space-y-2.5 animate-in fade-in-50">
                <div className="flex items-center justify-between">
                  <span className="text-xs font-bold text-emerald-300 flex items-center gap-1.5">
                    <Award className="h-4 w-4 text-amber-400" />
                    Baholash Natijasi
                  </span>
                  <Badge className="font-mono text-xs bg-emerald-600 text-white font-bold">
                    Score: {verifyResult.score} / 100
                  </Badge>
                </div>

                {/* Mezonlar tekshiruvi ro'yxati */}
                <div className="space-y-1">
                  {verifyResult.checks.map((check, cIdx) => (
                    <div key={cIdx} className="flex items-start gap-1.5 text-[11px] text-slate-200">
                      {check.passed ? (
                        <CheckCircle2 className="h-3.5 w-3.5 text-emerald-400 shrink-0 mt-0.5" />
                      ) : (
                        <XCircle className="h-3.5 w-3.5 text-rose-400 shrink-0 mt-0.5" />
                      )}
                      <div>
                        <div className="font-semibold text-slate-100">{check.name}</div>
                        <div className="text-[10px] text-slate-400">{check.message}</div>
                      </div>
                    </div>
                  ))}
                </div>

                {/* Muhandislik mulohazasi */}
                <div className="rounded bg-slate-900/90 p-2 text-[11px] text-slate-300 border border-slate-800">
                  <div className="text-[9px] uppercase font-bold text-cyan-400 mb-0.5">Muhandislik xulosasi:</div>
                  {missionLang === 'uz' ? verifyResult.feedbackUz : verifyResult.feedbackEn}
                </div>
              </div>
            )}
          </div>
        </div>
      </div>
    </div>
  )

  // Agar alohida suzuvchi darcha sifatida ochilgan bo'lsa
  if (win) {
    return (
      <WindowFrame
        win={win}
        icon={<Network className="h-5 w-5 text-cyan-400" />}
        title="ISP Operator Studio & City NOC"
        sub="Toshkent Shahar Yadrosi, Yevroosiyo Tier-1 Magistrali, Jonli Congestion Matrix va ISP Topshiriqlari"
      >
        {bodyContent}
      </WindowFrame>
    )
  }

  // To'liq ishchi faza sifatida ochilgan bo'lsa
  return bodyContent
}

function Input({ className, ...props }: React.InputHTMLAttributes<HTMLInputElement>) {
  return (
    <input
      className={cn(
        'rounded border border-input bg-transparent px-2 py-1 text-xs shadow-sm transition-colors focus-visible:outline-none focus-visible:ring-1 focus-visible:ring-ring disabled:cursor-not-allowed disabled:opacity-50',
        className
      )}
      {...props}
    />
  )
}
