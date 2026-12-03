/**
 * NetLab Geografik Xarita (Geo-Map Canvas)
 * 
 * - Dunyo va Markaziy Osiyo qorong'u metallik vektor xaritasi (Dark Slate / Neon Cyber NOC)
 * - Toshkent, Frankfurt, Nyu-York, Tokio, London, Singapur neon shahar mayoqlari
 * - Optik tolali kabellar (Subsea & Transcontinental) va oqayotgan foton impulslari
 * - 1-Click "⚡ Kabelni uzish (Cut Subsea Cable)" va "🔧 Kabelni ulash" (BGP Failover simulyatsiyasi)
 * - 1.1.1.1 BGP Anycast DNS / CDN vizualizatsiyasi va Edge Failover sinovi
 * - Global Internet shablonlarini to'g'ridan-to'g'ri yuklash
 */

import React, { useState, useMemo } from 'react'
import {
  Globe,
  Radio,
  Zap,
  AlertTriangle,
  CheckCircle2,
  Cable,
  Sliders,
} from 'lucide-react'
import { Button } from '@/components/ui/button'
import { Badge } from '@/components/ui/badge'
import { toast } from '@/components/ui/toast'
import { useStore, loadProject } from '@/lib/store'
import {
  CITY_PRESETS,
  SUBSEA_CABLES,
  ANYCAST_NODES,
  GEO_BLUEPRINTS,
  TASHKENT_DISTRICTS,
  type TashkentDistrict,
  calculateFiberMetrics,
  projectEquirectangular,
  generateCurvedGeoPath,
  resolveNearestAnycastPop,
  type CityPreset,
  type SubseaCableData,
  type AnycastPopNode,
  type MapViewMode,
  MAP_VIEW_BOUNDS,
} from '@/lib/geo'
import { api } from '@/lib/api'
import { cn } from '@/lib/utils'

interface GeoMapCanvasProps {
  onSwitchToSchematic?: () => void
}

export function GeoMapCanvas({ onSwitchToSchematic }: GeoMapCanvasProps) {
  const project = useStore((s) => s.project)
  const [viewMode, setViewMode] = useState<MapViewMode>('world')
  const [selectedCity, setSelectedCity] = useState<CityPreset | null>(null)
  const [selectedCable, setSelectedCable] = useState<SubseaCableData | null>(null)
  const [cables, setCables] = useState<SubseaCableData[]>(SUBSEA_CABLES)
  const [anycastNodes, setAnycastNodes] = useState<AnycastPopNode[]>(ANYCAST_NODES)
  const [anycastClientCity, setAnycastClientCity] = useState<string>('tashkent')
  const [anycastActive, setAnycastActive] = useState(true)
  const [showAnycastModal, setShowAnycastModal] = useState(false)
  const [showFiberDrawer, setShowFiberDrawer] = useState(false)
  const [sparkPos, setSparkPos] = useState<{ x: number; y: number } | null>(null)

  // O'lchamlar (Canvas SVG ViewBox)
  const W = 1000
  const H = 540

  // Joriy ko'rish chegaralari (World yoki Zoom)
  const currentBounds = MAP_VIEW_BOUNDS[viewMode]

  // Loyiha qurilmalari va shahar koordinatalarini bog'lash
  const deviceLocations = useMemo(() => {
    const map: Record<string, { devName: string; city: CityPreset; x: number; y: number }> = {}
    if (!project?.devices) return map

    for (const [devName, dev] of Object.entries(project.devices)) {
      const cityName = (dev.config?.city || '').toLowerCase()
      const districtName = (dev.config?.district || '').toLowerCase()
      let lat = dev.config?.lat
      let lon = dev.config?.lon

      let matchedCity: CityPreset | undefined = Object.values(CITY_PRESETS).find(
        (c) => c.name.toLowerCase() === cityName || c.uzName.toLowerCase() === cityName || c.id === cityName
      )

      if (districtName && TASHKENT_DISTRICTS[districtName]) {
        const d = TASHKENT_DISTRICTS[districtName]
        lat = d.lat
        lon = d.lon
        matchedCity = CITY_PRESETS.tashkent
      }

      if (lat !== undefined && lon !== undefined) {
        const { x, y } = projectEquirectangular(lat, lon, W, H, currentBounds)
        map[devName] = { devName, city: matchedCity || CITY_PRESETS.tashkent, x, y }
        continue
      }

      if (!matchedCity) {
        // Dev nomidan qidirish (masalan r_uztel -> tashkent, r_fra -> frankfurt, r_nyc -> new_york)
        if (devName.includes('uz') || devName.includes('tash') || devName.includes('sam')) {
          matchedCity = devName.includes('sam') ? CITY_PRESETS.samarkand : CITY_PRESETS.tashkent
        } else if (devName.includes('fra')) {
          matchedCity = CITY_PRESETS.frankfurt
        } else if (devName.includes('nyc') || devName.includes('ash')) {
          matchedCity = CITY_PRESETS.new_york
        } else if (devName.includes('tyo') || devName.includes('tokyo')) {
          matchedCity = CITY_PRESETS.tokyo
        } else if (devName.includes('sin')) {
          matchedCity = CITY_PRESETS.singapore
        } else if (devName.includes('almaty') || devName.includes('kz')) {
          matchedCity = CITY_PRESETS.almaty
        }
      }

      if (matchedCity) {
        const { x, y } = projectEquirectangular(matchedCity.lat, matchedCity.lon, W, H, currentBounds)
        map[devName] = { devName, city: matchedCity, x, y }
      }
    }
    return map
  }, [project.devices, currentBounds])

  // Tashkent 11 Tuman proyeksiyalari
  const projectedDistricts = useMemo(() => {
    const res: Record<string, { district: TashkentDistrict; x: number; y: number }> = {}
    for (const d of Object.values(TASHKENT_DISTRICTS)) {
      const { x, y } = projectEquirectangular(d.lat, d.lon, W, H, currentBounds)
      if (x >= -60 && x <= W + 60 && y >= -60 && y <= H + 60) {
        res[d.id] = { district: d, x, y }
      }
    }
    return res
  }, [currentBounds])

  // Loyiha kabellari va qurilmalararo linklar
  const projectedDeviceLinks = useMemo(() => {
    if (!project?.links) return []
    const res: { id: string; x1: number; y1: number; x2: number; y2: number; bw?: number; up?: boolean }[] = []
    for (const [lId, l] of Object.entries(project.links)) {
      const d1 = deviceLocations[l.a.dev]
      const d2 = deviceLocations[l.b.dev]
      if (d1 && d2) {
        res.push({
          id: lId,
          x1: d1.x,
          y1: d1.y,
          x2: d2.x,
          y2: d2.y,
          bw: l.params?.bw,
          up: l.up !== false,
        })
      }
    }
    return res
  }, [project.links, deviceLocations])

  // Shaharlarning ekrandagi koordinatalari
  const projectedCities = useMemo(() => {
    const result: Record<string, { city: CityPreset; x: number; y: number; devCount: number }> = {}
    for (const city of Object.values(CITY_PRESETS)) {
      const { x, y } = projectEquirectangular(city.lat, city.lon, W, H, currentBounds)
      // Chegaradan tashqaridagi shaharlarni filtrlash
      if (x >= -40 && x <= W + 40 && y >= -40 && y <= H + 40) {
        const devCount = Object.values(deviceLocations).filter((d) => d.city.id === city.id).length
        result[city.id] = { city, x, y, devCount }
      }
    }
    return result
  }, [currentBounds, deviceLocations])

  // Subsea va magistral tolalarning SVG yo'llari
  const projectedCables = useMemo(() => {
    return cables.map((cable) => {
      const fromCity = CITY_PRESETS[cable.fromCity]
      const toCity = CITY_PRESETS[cable.toCity]
      if (!fromCity || !toCity) return null

      const p1 = projectEquirectangular(fromCity.lat, fromCity.lon, W, H, currentBounds)
      const p2 = projectEquirectangular(toCity.lat, toCity.lon, W, H, currentBounds)

      const waypoints = cable.waypoints?.map(([wLat, wLon]) =>
        projectEquirectangular(wLat, wLon, W, H, currentBounds)
      )

      const pathD = generateCurvedGeoPath(p1, p2, 0.18, waypoints)
      const midX = (p1.x + p2.x) / 2
      const midY = (p1.y + p2.y) / 2 - 12

      return {
        ...cable,
        p1,
        p2,
        pathD,
        midX,
        midY,
        fromCityObj: fromCity,
        toCityObj: toCity,
      }
    }).filter(Boolean) as (SubseaCableData & {
      p1: { x: number; y: number }
      p2: { x: number; y: number }
      pathD: string
      midX: number
      midY: number
      fromCityObj: CityPreset
      toCityObj: CityPreset
    })[]
  }, [cables, currentBounds])

  // Anycast POP eng yaqin tugunini aniqlash
  const anycastResolution = useMemo(() => {
    return resolveNearestAnycastPop(anycastClientCity, anycastNodes)
  }, [anycastClientCity, anycastNodes])

  // 1-Click Kabelni Uzish (Cut Cable)
  const handleCutCable = (cableId: string, e?: React.MouseEvent) => {
    if (e) e.stopPropagation()
    const targetCable = cables.find((c) => c.id === cableId)
    if (!targetCable) return

    // Uzilish nuqtasida uchqun animatsiyasi
    const projCable = projectedCables.find((c) => c.id === cableId)
    if (projCable) {
      setSparkPos({ x: projCable.midX, y: projCable.midY })
      setTimeout(() => setSparkPos(null), 1800)
    }

    setCables((prev) =>
      prev.map((c) => (c.id === cableId ? { ...c, status: 'cut' } : c))
    )

    // Backend bilan sinxronizatsiya
    api.post('/api/geo/cable-cut', { cable_id: cableId, action: 'cut' }).catch(() => {})

    toast(
      `🚨 ${targetCable.code} KABELI UZILDI! BGP qayta yo'naltirdi: ${targetCable.rttMs}ms ➔ ${targetCable.failoverRttMs || 210}ms (${targetCable.alternatePathName || 'Zaxira tranzit'})`,
      'error'
    )
  }

  // 1-Click Kabelni Tiklash (Repair Cable)
  const handleRepairCable = (cableId: string, e?: React.MouseEvent) => {
    if (e) e.stopPropagation()
    const targetCable = cables.find((c) => c.id === cableId)
    if (!targetCable) return

    setCables((prev) =>
      prev.map((c) => (c.id === cableId ? { ...c, status: 'operational' } : c))
    )

    // Backend bilan sinxronizatsiya
    api.post('/api/geo/cable-cut', { cable_id: cableId, action: 'repair' }).catch(() => {})

    toast(
      `🔧 ${targetCable.code} MAGISTRALI TIKLANDI! BGP birlamchi to'g'ri yo'lga qaytdi (${targetCable.rttMs}ms RTT)`,
      'ok'
    )
  }

  // Anycast Edge Tugunini yoqish/o'chirish (Failover simulyatsiyasi)
  const toggleAnycastNode = (cityId: string) => {
    setAnycastNodes((prev) =>
      prev.map((n) => (n.cityId === cityId ? { ...n, active: !n.active } : n))
    )
    const node = anycastNodes.find((n) => n.cityId === cityId)
    if (node?.active) {
      toast(`⚡ ${node.cityName} Anycast POP o'chirildi! BGP 1.1.1.1 e'lonini qaytarib oldi`, 'warn')
    } else {
      toast(`✅ ${node?.cityName} Anycast POP tiklandi! 1.1.1.1 prefiksi e'lon qilindi`, 'ok')
    }
  }

  // Shablonni 1-click yuklash
  const handleLoadBlueprint = async (bpKey: string) => {
    const bp = GEO_BLUEPRINTS[bpKey]
    if (!bp) return

    try {
      // Backend orqali yuklashga harakat qilish
      await api.post(`/api/geo/blueprints/${bpKey}/load`, {})
      const loadedProj = bp.get()
      loadProject(loadedProj)
      toast(`${bp.title} yuklandi!`, 'ok')
    } catch {
      // Agar backend yo'q bo'lsa, to'g'ridan-to'g'ri frontend generatoridan yuklash
      const loadedProj = bp.get()
      loadProject(loadedProj)
      toast(`${bp.title} yuklandi! (Frontend Direct)`, 'ok')
    }

    if (bpKey === 'uzbekistan_backbone') {
      setViewMode('central_asia')
    } else if (bpKey === 'global_transcontinental') {
      setViewMode('world')
    }
  }

  // Anycast nurlarining yo'li (Client -> Anycast POP)
  const anycastBeamPath = useMemo(() => {
    if (!anycastResolution || !projectedCities[anycastClientCity]) return null
    const client = projectedCities[anycastClientCity]
    const pop = projectedCities[anycastResolution.node.cityId]
    if (!client || !pop) return null
    return generateCurvedGeoPath(client, pop, 0.22)
  }, [anycastResolution, projectedCities, anycastClientCity])

  return (
    <div className="relative h-full w-full select-none overflow-hidden bg-[#070b14] font-sans text-slate-100 flex flex-col">
      {/* ─── Yuqori Boshqaruv Paneli (HUD Toolbar) ─── */}
      <div className="glass z-20 flex shrink-0 items-center justify-between border-b border-cyan-950/60 bg-[#090e1c]/80 px-3 py-2 backdrop-blur-md">
        <div className="flex items-center gap-2">
          <div className="flex items-center gap-1.5 rounded-lg bg-cyan-950/50 px-2.5 py-1 border border-cyan-500/30 text-cyan-400 font-mono text-xs shadow-[0_0_12px_rgba(6,182,212,0.2)]">
            <Globe className="h-4 w-4 animate-spin-slow text-cyan-400" />
            <span className="font-bold tracking-wider uppercase">Geografik Xarita</span>
            <span className="text-[10px] text-cyan-500/70 border-l border-cyan-500/30 pl-1.5">v2.5 Optical Core</span>
          </div>

          {/* Hududiy ko'rinish filtrlari (World ➔ Continent ➔ City) */}
          <div className="flex items-center rounded-md bg-slate-900/80 p-0.5 border border-slate-800 text-[11px] overflow-x-auto">
            <button
              onClick={() => setViewMode('world')}
              className={cn(
                'flex items-center gap-1 rounded px-2 py-1 transition-all whitespace-nowrap',
                viewMode === 'world' ? 'bg-cyan-600 text-white font-semibold shadow' : 'text-slate-400 hover:text-white'
              )}
            >
              <span>🌍 Dunyo</span>
            </button>
            <button
              onClick={() => setViewMode('eurasia')}
              className={cn(
                'flex items-center gap-1 rounded px-2 py-1 transition-all whitespace-nowrap',
                viewMode === 'eurasia' ? 'bg-indigo-600 text-white font-semibold shadow' : 'text-slate-400 hover:text-white'
              )}
            >
              <span>🌐 Yevroosiyo</span>
            </button>
            <button
              onClick={() => setViewMode('central_asia')}
              className={cn(
                'flex items-center gap-1 rounded px-2 py-1 transition-all whitespace-nowrap',
                viewMode === 'central_asia' ? 'bg-emerald-600 text-white font-semibold shadow' : 'text-slate-400 hover:text-white'
              )}
            >
              <span>🇺🇿 O'zbekiston</span>
            </button>
            <button
              onClick={() => setViewMode('tashkent_city')}
              className={cn(
                'flex items-center gap-1 rounded px-2 py-1 transition-all whitespace-nowrap',
                viewMode === 'tashkent_city' ? 'bg-teal-600 text-white font-semibold shadow' : 'text-slate-400 hover:text-white'
              )}
            >
              <span>🏙️ Toshkent Shahar (11 Tuman)</span>
            </button>
            <button
              onClick={() => setViewMode('europe')}
              className={cn(
                'flex items-center gap-1 rounded px-2 py-1 transition-all whitespace-nowrap',
                viewMode === 'europe' ? 'bg-sky-600 text-white font-semibold shadow' : 'text-slate-400 hover:text-white'
              )}
            >
              <span>🇪🇺 Yevropa</span>
            </button>
            <button
              onClick={() => setViewMode('north_america')}
              className={cn(
                'flex items-center gap-1 rounded px-2 py-1 transition-all whitespace-nowrap',
                viewMode === 'north_america' ? 'bg-amber-600 text-white font-semibold shadow' : 'text-slate-400 hover:text-white'
              )}
            >
              <span>🇺🇸 AQSH</span>
            </button>
          </div>
        </div>

        {/* Tezkor Blueprints & Anycast & Sxematik Switcher */}
        <div className="flex items-center gap-1.5">
          {/* 1-Click Internet Shablonlari */}
          <div className="hidden lg:flex items-center gap-1 rounded-lg bg-slate-900/60 p-0.5 border border-slate-800">
            {Object.entries(GEO_BLUEPRINTS).map(([key, bp]) => (
              <Button
                key={key}
                variant="ghost"
                size="xs"
                className="h-6 px-2 text-[10.5px] hover:bg-cyan-950/40 hover:text-cyan-300 text-slate-300"
                onClick={() => handleLoadBlueprint(key)}
                title={bp.desc}
              >
                <span className="mr-1">{bp.icon}</span>
                <span>{key === 'uzbekistan_backbone' ? "O'zbekiston Magistrali" : key === 'global_transcontinental' ? 'Global Tier-1' : 'GPON FTTH'}</span>
              </Button>
            ))}
          </div>

          {/* Anycast DNS Monitoring Toggle */}
          <Button
            variant={anycastActive ? 'secondary' : 'outline'}
            size="xs"
            className={cn(
              'h-7 px-2.5 text-xs font-mono transition-all',
              anycastActive ? 'bg-amber-500/20 text-amber-300 border border-amber-500/40 shadow-[0_0_10px_rgba(245,158,11,0.2)]' : 'text-slate-400'
            )}
            onClick={() => setShowAnycastModal(true)}
            title="1.1.1.1 BGP Anycast DNS monitori"
          >
            <Radio className="h-3.5 w-3.5 mr-1 text-amber-400 animate-pulse" />
            <span>Anycast 1.1.1.1 ({anycastResolution?.rttMs}ms)</span>
          </Button>

          {/* Suvosti kabel tafsilotlari paneli */}
          <Button
            variant="ghost"
            size="xs"
            className="h-7 px-2 text-xs text-slate-300 hover:text-white hover:bg-slate-800/80"
            onClick={() => setShowFiberDrawer(!showFiberDrawer)}
            title="Xalqaro optik kabellar ro'yxati va holati"
          >
            <Cable className="h-3.5 w-3.5 mr-1 text-cyan-400" />
            <span>Kabellar ({cables.filter((c) => c.status === 'operational').length}/{cables.length})</span>
          </Button>

          {/* Sxematik doskaga qaytish toggle switch */}
          {onSwitchToSchematic && (
            <Button
              variant="outline"
              size="xs"
              className="h-7 px-2.5 text-xs bg-cyan-950/40 border-cyan-500/40 text-cyan-300 hover:bg-cyan-900/60 transition-colors"
              onClick={onSwitchToSchematic}
              title="Sxematik tarmoq doskasiga qaytish"
            >
              <Sliders className="h-3.5 w-3.5 mr-1" />
              <span>📐 Sxematik doska</span>
            </Button>
          )}
        </div>
      </div>

      {/* ─── Asosiy SVG Vektor Xaritasi ─── */}
      <div className="relative flex-1 min-h-0 w-full overflow-hidden">
        <svg
          viewBox={`0 0 ${W} ${H}`}
          className="h-full w-full select-none"
          style={{ background: 'radial-gradient(circle at 50% 50%, #0d1527 0%, #060913 100%)' }}
        >
          <defs>
            {/* Neon yorug'lik filtrlari */}
            <filter id="emerald-glow" x="-30%" y="-30%" width="160%" height="160%">
              <feGaussianBlur stdDeviation="3" result="blur" />
              <feMerge>
                <feMergeNode in="blur" />
                <feMergeNode in="SourceGraphic" />
              </feMerge>
            </filter>
            <filter id="cyan-glow" x="-30%" y="-30%" width="160%" height="160%">
              <feGaussianBlur stdDeviation="3" result="blur" />
              <feMerge>
                <feMergeNode in="blur" />
                <feMergeNode in="SourceGraphic" />
              </feMerge>
            </filter>
            <filter id="amber-glow" x="-30%" y="-30%" width="160%" height="160%">
              <feGaussianBlur stdDeviation="3.5" result="blur" />
              <feMerge>
                <feMergeNode in="blur" />
                <feMergeNode in="SourceGraphic" />
              </feMerge>
            </filter>
            <filter id="spark-glow" x="-50%" y="-50%" width="200%" height="200%">
              <feGaussianBlur stdDeviation="5" result="blur" />
              <feMerge>
                <feMergeNode in="blur" />
                <feMergeNode in="SourceGraphic" />
              </feMerge>
            </filter>

            {/* Foton impulsi gradienti */}
            <linearGradient id="fiber-pulse-grad" x1="0%" y1="0%" x2="100%" y2="0%">
              <stop offset="0%" stopColor="#38bdf8" stopOpacity="0.2" />
              <stop offset="50%" stopColor="#38bdf8" stopOpacity="1" />
              <stop offset="100%" stopColor="#ffffff" stopOpacity="1" />
            </linearGradient>
          </defs>

          {/* Graticule chiziqlari (Ekvator, Tropiklar, Meridianlar) */}
          <g className="graticule opacity-25" stroke="#1e293b" strokeWidth="0.8" strokeDasharray="3 3">
            {/* Meridianlar */}
            {[100, 250, 400, 550, 700, 850].map((mx) => (
              <line key={mx} x1={mx} y1={0} x2={mx} y2={H} />
            ))}
            {/* Parallellar */}
            {[90, 180, 270, 360, 450].map((my) => (
              <line key={my} x1={0} y1={my} x2={W} y2={my} />
            ))}
            {/* Ekvator chizig'i */}
            <line x1={0} y1={H / 2} x2={W} y2={H / 2} stroke="#334155" strokeWidth="1" strokeDasharray="none" />
          </g>

          {/* Dunyo qit'alari metallik vektor qatlami */}
          <g className="continents">
            {/* Shimoliy Amerika */}
            <path
              d="M 120,60 Q 160,50 220,70 Q 260,110 240,180 Q 210,240 180,250 Q 150,220 130,160 Z"
              fill="#121a2d"
              stroke="#1e293b"
              strokeWidth="1.2"
            />
            {/* Grenlandiya */}
            <path
              d="M 280,45 Q 320,40 330,75 Q 300,95 280,75 Z"
              fill="#0f172a"
              stroke="#1e293b"
              strokeWidth="1"
            />
            {/* Janubiy Amerika */}
            <path
              d="M 220,270 Q 280,290 270,370 Q 240,460 210,480 Q 200,400 210,320 Z"
              fill="#111827"
              stroke="#1e293b"
              strokeWidth="1.2"
            />
            {/* Yevropa */}
            <path
              d="M 440,80 Q 520,70 540,130 Q 500,180 440,170 Q 420,130 440,80 Z"
              fill="#141e33"
              stroke="#2563eb"
              strokeWidth="0.8"
              strokeOpacity="0.4"
            />
            {/* Britaniya orollari */}
            <path
              d="M 430,95 Q 445,95 440,120 Q 425,120 430,95 Z"
              fill="#1e293b"
              stroke="#38bdf8"
              strokeWidth="0.8"
              strokeOpacity="0.6"
            />
            {/* Afrika */}
            <path
              d="M 440,190 Q 530,190 530,280 Q 500,400 460,420 Q 410,320 420,220 Z"
              fill="#0f172a"
              stroke="#1e293b"
              strokeWidth="1.2"
            />
            {/* Rossiya / Yevroosiyo shimoli */}
            <path
              d="M 520,60 Q 750,45 880,70 Q 860,140 700,140 Q 560,130 520,60 Z"
              fill="#11192e"
              stroke="#1e293b"
              strokeWidth="1"
            />
            {/* Markaziy Osiyo va O'zbekiston (Yuqori yorug'lik bilan) */}
            <path
              d="M 550,140 Q 640,130 670,180 Q 640,240 570,220 Q 540,180 550,140 Z"
              fill="#132238"
              stroke="#10b981"
              strokeWidth="1.2"
              strokeOpacity="0.7"
              filter="url(#emerald-glow)"
            />
            {/* Janubiy Osiyo / Hindiston */}
            <path
              d="M 640,220 Q 690,230 680,310 Q 650,330 630,270 Z"
              fill="#101826"
              stroke="#1e293b"
              strokeWidth="1"
            />
            {/* Sharqiy Osiyo va Xitoy */}
            <path
              d="M 680,140 Q 820,150 820,240 Q 750,280 680,240 Z"
              fill="#11192c"
              stroke="#1e293b"
              strokeWidth="1"
            />
            {/* Yaponiya orollari */}
            <path
              d="M 850,150 Q 875,170 860,220 Q 845,200 850,150 Z"
              fill="#1e1b4b"
              stroke="#a855f7"
              strokeWidth="1"
              strokeOpacity="0.8"
            />
            {/* Janubi-sharqiy Osiyo / Indoneziya */}
            <path
              d="M 720,290 Q 800,300 810,340 Q 750,360 720,290 Z"
              fill="#0f172a"
              stroke="#1e293b"
              strokeWidth="1"
            />
            {/* Avstraliya */}
            <path
              d="M 780,380 Q 880,370 880,450 Q 810,480 780,420 Z"
              fill="#111827"
              stroke="#1e293b"
              strokeWidth="1.2"
            />
          </g>

          {/* Subsea va Transkontinental Optik Tolalar */}
          <g className="fiber-cables">
            {projectedCables.map((cable) => {
              const isCut = cable.status === 'cut'
              const isSelected = selectedCable?.id === cable.id
              const strokeColor = isCut
                ? '#ef4444'
                : cable.medium === 'subsea'
                ? '#06b6d4'
                : '#10b981'

              return (
                <g
                  key={cable.id}
                  className="cursor-pointer group"
                  onClick={() => {
                    setSelectedCable(cable)
                    toast(`${cable.name}: ${cable.distanceKm.toLocaleString()} km · ${cable.rttMs}ms RTT`, 'info')
                  }}
                >
                  {/* Orqa fon kengroq ushlovchi invisible stroke */}
                  <path
                    d={cable.pathD}
                    fill="none"
                    stroke="transparent"
                    strokeWidth="18"
                  />

                  {/* Tashqi Neon Nuri (Glow) */}
                  <path
                    d={cable.pathD}
                    fill="none"
                    stroke={strokeColor}
                    strokeWidth={isSelected ? '6' : '3.5'}
                    strokeOpacity={isCut ? '0.3' : '0.2'}
                    strokeDasharray={isCut ? '8 6' : undefined}
                    filter={isCut ? undefined : 'url(#cyan-glow)'}
                  />

                  {/* Asosiy Optik Yadrosi (Core Laser Line) */}
                  <path
                    d={cable.pathD}
                    fill="none"
                    stroke={strokeColor}
                    strokeWidth={isSelected ? '2.5' : isCut ? '1.8' : '1.5'}
                    strokeDasharray={isCut ? '6 6' : undefined}
                  />

                  {/* Jonli Foton Impulsi (Active Light Pulse Particle) */}
                  {!isCut && (
                    <circle r="3.5" fill="#ffffff" filter="url(#cyan-glow)">
                      <animateMotion
                        path={cable.pathD}
                        dur={`${Math.max(1.8, cable.rttMs / 25)}s`}
                        repeatCount="indefinite"
                      />
                    </circle>
                  )}

                  {/* Kabel Markazidagi Yorliq va Tugma */}
                  <g
                    transform={`translate(${cable.midX}, ${cable.midY})`}
                    className="transition-transform group-hover:scale-110"
                  >
                    <rect
                      x="-55"
                      y="-12"
                      width="110"
                      height="24"
                      rx="5"
                      fill={isCut ? '#450a0a' : '#091528'}
                      stroke={isCut ? '#ef4444' : '#0ea5e9'}
                      strokeWidth="1"
                      className="drop-shadow-md"
                    />
                    <text
                      x="0"
                      y="3.5"
                      textAnchor="middle"
                      fill={isCut ? '#fca5a5' : '#38bdf8'}
                      fontSize="9"
                      fontWeight="bold"
                      fontFamily="monospace"
                    >
                      {cable.code} · {isCut ? '❌ UZILGAN' : `${cable.rttMs}ms`}
                    </text>
                  </g>
                </g>
              )
            })}
          </g>

          {/* BGP Anycast Lazeri (Client -> Nearest Edge) */}
          {anycastActive && anycastBeamPath && (
            <g className="anycast-beam">
              <path
                d={anycastBeamPath}
                fill="none"
                stroke="#f59e0b"
                strokeWidth="2.5"
                strokeDasharray="4 4"
                className="animate-pulse"
                filter="url(#amber-glow)"
              />
              <circle r="4" fill="#fbbf24">
                <animateMotion path={anycastBeamPath} dur="0.9s" repeatCount="indefinite" />
              </circle>
            </g>
          )}

          {/* Uchqun portlashi animatsiyasi (Kabel uzilganda) */}
          {sparkPos && (
            <g transform={`translate(${sparkPos.x}, ${sparkPos.y})`} filter="url(#spark-glow)">
              <circle r="22" fill="#ef4444" fillOpacity="0.4" className="animate-ping" />
              <circle r="12" fill="#fca5a5" />
              <text x="0" y="4" textAnchor="middle" fill="#ffffff" fontSize="12" fontWeight="bold">
                💥
              </text>
            </g>
          )}

          {/* Neon Shahar Mayoqlar (City Beacons) */}
          <g className="city-beacons">
            {Object.values(projectedCities).map(({ city, x, y, devCount }) => {
              const isSelected = selectedCity?.id === city.id
              const isAnycastPop = anycastNodes.some((n) => n.cityId === city.id && n.active)

              return (
                <g
                  key={city.id}
                  transform={`translate(${x}, ${y})`}
                  className="cursor-pointer group"
                  onClick={() => {
                    setSelectedCity(city)
                    toast(`${city.uzName} (${city.country}) — ${city.asName || 'Magistral Tugun'}`, 'info')
                  }}
                >
                  {/* Sonar Radar to'lqini (Pulsing ring) */}
                  <circle
                    r="14"
                    fill="none"
                    stroke={city.color}
                    strokeWidth="1.2"
                    strokeOpacity="0.4"
                    className="animate-ping"
                  />

                  {/* Asosiy Mayoq Doirasi */}
                  <circle
                    r={isSelected ? '6.5' : '4.5'}
                    fill={city.color}
                    stroke="#ffffff"
                    strokeWidth="1.2"
                    filter={city.id === 'tashkent' ? 'url(#emerald-glow)' : 'url(#cyan-glow)'}
                  />

                  {/* Anycast POP belgisi */}
                  {isAnycastPop && (
                    <circle
                      r="9"
                      fill="none"
                      stroke="#f59e0b"
                      strokeWidth="1.5"
                      strokeDasharray="2 2"
                      className="animate-spin-slow"
                    />
                  )}

                  {/* Shahar Nomi Yorlig'i */}
                  <g transform="translate(0, 16)">
                    <rect
                      x="-42"
                      y="-8"
                      width="84"
                      height="16"
                      rx="3"
                      fill="#0b1329"
                      fillOpacity="0.85"
                      stroke={isSelected ? city.color : '#1e293b'}
                      strokeWidth="0.8"
                    />
                    <text
                      x="0"
                      y="3.5"
                      textAnchor="middle"
                      fill={city.color}
                      fontSize="8.5"
                      fontWeight="bold"
                      fontFamily="sans-serif"
                    >
                      {city.uzName} {devCount > 0 ? `(${devCount})` : ''}
                    </text>
                  </g>
                </g>
              )
            })}
          </g>

          {/* Tashkent 11 Tumanlari (Tashkent City yoki Regional Mode) */}
          {(viewMode === 'tashkent_city' || viewMode === 'central_asia') && (
            <g className="tashkent-districts">
              {Object.values(projectedDistricts).map(({ district, x, y }) => (
                <g key={district.id} transform={`translate(${x}, ${y})`} className="cursor-pointer group">
                  <circle r="14" fill={district.color} fillOpacity="0.2" stroke={district.color} strokeWidth="1" className="animate-ping" />
                  <circle r="6" fill={district.color} stroke="#ffffff" strokeWidth="1" />
                  <g transform="translate(0, 14)">
                    <rect x="-35" y="-7" width="70" height="14" rx="2" fill="#020617" fillOpacity="0.8" stroke="#1e293b" />
                    <text x="0" y="3" textAnchor="middle" fill="#f8fafc" fontSize="7.5" fontWeight="bold">
                      {district.name}
                    </text>
                  </g>
                </g>
              ))}
            </g>
          )}

          {/* Loyiha qurilmalari orasidagi faol kabellar va o'tkazuvchanlik */}
          {projectedDeviceLinks.length > 0 && (
            <g className="project-device-links">
              {projectedDeviceLinks.map((dl) => (
                <line
                  key={dl.id}
                  x1={dl.x1}
                  y1={dl.y1}
                  x2={dl.x2}
                  y2={dl.y2}
                  stroke={dl.up ? (dl.bw && dl.bw >= 40000 ? '#06b6d4' : '#10b981') : '#ef4444'}
                  strokeWidth={dl.bw && dl.bw >= 100000 ? '2' : '1.2'}
                  strokeOpacity={dl.up ? '0.7' : '0.9'}
                  strokeDasharray={dl.up ? undefined : '4 2'}
                />
              ))}
            </g>
          )}
        </svg>

        {/* ─── 1-Click Kabelni Uzish / Tiklash Tezkor Floating Kartochkasi ─── */}
        {selectedCable && (
          <div className="glass absolute bottom-4 left-4 z-30 flex max-w-sm flex-col gap-2 rounded-xl border border-cyan-500/30 bg-[#0a1224]/90 p-3.5 shadow-2xl backdrop-blur-md animate-in fade-in slide-in-from-bottom-2">
            <div className="flex items-center justify-between border-b border-slate-800 pb-2">
              <div className="flex items-center gap-2">
                <Cable className="h-4 w-4 text-cyan-400" />
                <span className="font-bold text-xs text-white">{selectedCable.name}</span>
              </div>
              <Badge
                variant={selectedCable.status === 'operational' ? 'success' : 'destructive'}
                className="text-[10px] uppercase font-mono"
              >
                {selectedCable.status === 'operational' ? 'UP (Faol)' : 'UZILGAN (CUT)'}
              </Badge>
            </div>

            <div className="grid grid-cols-2 gap-2 text-[11px] font-mono text-slate-300">
              <div className="flex flex-col">
                <span className="text-[10px] text-slate-500">Tola Masofasi:</span>
                <span className="font-semibold text-cyan-400">{selectedCable.distanceKm.toLocaleString()} km</span>
              </div>
              <div className="flex flex-col">
                <span className="text-[10px] text-slate-500">Optik Kechikish (RTT):</span>
                <span className="font-semibold text-emerald-400">{selectedCable.rttMs} ms</span>
              </div>
              <div className="flex flex-col">
                <span className="text-[10px] text-slate-500">O'tkazuvchanlik:</span>
                <span className="font-semibold text-amber-400">{selectedCable.capacityTbps} Tbps DWDM</span>
              </div>
              <div className="flex flex-col">
                <span className="text-[10px] text-slate-500">Muhit:</span>
                <span className="font-semibold text-sky-400">
                  {selectedCable.medium === 'subsea' ? '🌊 Suvosti kabeli' : '🏔️ Quruqlik tolası'}
                </span>
              </div>
            </div>

            <p className="text-[10.5px] text-slate-400 leading-snug">
              {selectedCable.description}
            </p>

            {/* BGP Failover / Holat Boshqaruvi Tugmalari */}
            <div className="flex items-center gap-2 pt-1 border-t border-slate-800/80">
              {selectedCable.status === 'operational' ? (
                <Button
                  size="sm"
                  variant="destructive"
                  className="w-full h-8 text-xs font-bold gap-1.5 shadow-lg shadow-rose-950/50"
                  onClick={(e) => handleCutCable(selectedCable.id, e)}
                >
                  <Zap className="h-3.5 w-3.5 fill-current" />
                  <span>⚡ Kabelni uzish (Cut Subsea Cable)</span>
                </Button>
              ) : (
                <Button
                  size="sm"
                  className="w-full h-8 text-xs font-bold gap-1.5 bg-emerald-600 hover:bg-emerald-500 text-white shadow-lg shadow-emerald-950/50"
                  onClick={(e) => handleRepairCable(selectedCable.id, e)}
                >
                  <CheckCircle2 className="h-3.5 w-3.5" />
                  <span>🔧 Kabelni ulash (Repair Cable)</span>
                </Button>
              )}
            </div>

            {/* Agar kabel uzilgan bo'lsa, BGP Failover tafsiloti */}
            {selectedCable.status === 'cut' && (
              <div className="rounded-lg bg-rose-950/40 border border-rose-500/30 p-2 text-[10.5px] text-rose-200 flex flex-col gap-1">
                <div className="flex items-center gap-1 font-bold text-rose-300">
                  <AlertTriangle className="h-3.5 w-3.5" />
                  <span>BGP Failover Yoqildi!</span>
                </div>
                <div>{selectedCable.failoverReason}</div>
                <div className="font-mono font-bold text-amber-300">
                  Kechikish: {selectedCable.rttMs}ms ➔ {selectedCable.failoverRttMs}ms (+{Math.round((selectedCable.failoverRttMs || 0) - selectedCable.rttMs)}ms)
                </div>
              </div>
            )}
          </div>
        )}

        {/* ─── Tanlangan Shahar Ma'lumotlari Kartochkasi ─── */}
        {selectedCity && (
          <div className="glass absolute top-4 right-4 z-30 flex w-72 flex-col gap-2 rounded-xl border border-cyan-500/30 bg-[#0a1224]/90 p-3.5 shadow-2xl backdrop-blur-md animate-in fade-in slide-in-from-top-2">
            <div className="flex items-center justify-between border-b border-slate-800 pb-2">
              <div className="flex items-center gap-2">
                <span className="text-base">{selectedCity.countryCode === 'UZ' ? '🇺🇿' : '🌐'}</span>
                <div>
                  <span className="font-bold text-sm text-white">{selectedCity.uzName}</span>
                  <div className="text-[10px] text-slate-400">{selectedCity.country}</div>
                </div>
              </div>
              <Badge variant="outline" className="text-[10px] font-mono border-cyan-500/40 text-cyan-400">
                {selectedCity.asNumber || 'Tier-1'}
              </Badge>
            </div>

            <div className="flex flex-col gap-1 text-[11px] text-slate-300">
              <div className="flex justify-between">
                <span className="text-slate-500">Operator / IXP:</span>
                <span className="font-semibold text-cyan-300">{selectedCity.asName || selectedCity.ixp}</span>
              </div>
              <div className="flex justify-between">
                <span className="text-slate-500">Koordinatalar:</span>
                <span className="font-mono text-slate-300">{selectedCity.lat.toFixed(2)}°N, {selectedCity.lon.toFixed(2)}°E</span>
              </div>
              <div className="flex justify-between">
                <span className="text-slate-500">Toshkentgacha masofa:</span>
                <span className="font-mono text-emerald-400">
                  {selectedCity.id === 'tashkent'
                    ? '0 km (Lokal)'
                    : `${calculateFiberMetrics(CITY_PRESETS.tashkent.lat, CITY_PRESETS.tashkent.lon, selectedCity.lat, selectedCity.lon).cableKm.toLocaleString()} km`}
                </span>
              </div>
              <div className="flex justify-between">
                <span className="text-slate-500">Toshkent RTT kechikishi:</span>
                <span className="font-mono text-amber-400">
                  {selectedCity.id === 'tashkent'
                    ? '< 1 ms'
                    : calculateFiberMetrics(CITY_PRESETS.tashkent.lat, CITY_PRESETS.tashkent.lon, selectedCity.lat, selectedCity.lon).formattedDelay}
                </span>
              </div>
            </div>

            <div className="flex gap-1.5 pt-1 border-t border-slate-800">
              <Button
                size="xs"
                variant="outline"
                className="w-full text-[10.5px] border-slate-700 hover:bg-slate-800"
                onClick={() => setAnycastClientCity(selectedCity.id)}
              >
                Mijoz qilib belgilash (Ping 1.1.1.1)
              </Button>
            </div>
          </div>
        )}

        {/* ─── Xalqaro Tolalar Ro'yxati Draweri (Show Fiber Drawer) ─── */}
        {showFiberDrawer && (
          <div className="glass absolute top-4 left-4 z-40 flex w-80 max-h-[85vh] flex-col gap-2 rounded-xl border border-cyan-500/40 bg-[#0a1224]/95 p-3.5 shadow-2xl backdrop-blur-md overflow-hidden animate-in fade-in slide-in-from-left-4">
            <div className="flex items-center justify-between border-b border-slate-800 pb-2">
              <div className="flex items-center gap-1.5">
                <Cable className="h-4 w-4 text-cyan-400" />
                <span className="font-bold text-xs text-white">Xalqaro Magistral Tolalar</span>
              </div>
              <Button
                variant="ghost"
                size="icon"
                className="h-6 w-6 text-slate-400 hover:text-white"
                onClick={() => setShowFiberDrawer(false)}
              >
                ✕
              </Button>
            </div>

            <div className="flex flex-col gap-2 overflow-y-auto pr-1 no-scrollbar text-xs">
              {cables.map((cable) => {
                const isCut = cable.status === 'cut'
                return (
                  <div
                    key={cable.id}
                    onClick={() => setSelectedCable(cable)}
                    className={cn(
                      'flex flex-col gap-1 rounded-lg border p-2 cursor-pointer transition-colors',
                      isCut
                        ? 'border-rose-500/50 bg-rose-950/20 hover:bg-rose-950/40'
                        : 'border-slate-800/80 bg-slate-900/60 hover:border-cyan-500/40 hover:bg-slate-900'
                    )}
                  >
                    <div className="flex items-center justify-between">
                      <span className="font-semibold text-slate-200">{cable.code}</span>
                      <span className={cn('text-[10px] font-mono px-1.5 py-0.5 rounded', isCut ? 'bg-rose-900/60 text-rose-300' : 'bg-emerald-900/60 text-emerald-300')}>
                        {isCut ? 'UZILGAN' : `${cable.rttMs}ms RTT`}
                      </span>
                    </div>
                    <div className="text-[10.5px] text-slate-400 truncate">{cable.name}</div>
                    <div className="flex items-center justify-between text-[10px] text-slate-500">
                      <span>{cable.distanceKm.toLocaleString()} km</span>
                      <span>{cable.capacityTbps} Tbps DWDM</span>
                    </div>
                  </div>
                )
              })}
            </div>
          </div>
        )}

        {/* ─── Anycast DNS / CDN Interaktiv Simulyator Modali ─── */}
        {showAnycastModal && (
          <div className="fixed inset-0 z-50 flex items-center justify-center bg-black/60 backdrop-blur-sm p-4 animate-in fade-in">
            <div className="glass flex w-full max-w-xl flex-col gap-3 rounded-2xl border border-amber-500/40 bg-[#0a1224]/95 p-5 shadow-2xl text-slate-100">
              <div className="flex items-center justify-between border-b border-slate-800 pb-3">
                <div className="flex items-center gap-2">
                  <div className="grid h-8 w-8 place-items-center rounded-lg bg-amber-500/20 text-amber-400">
                    <Radio className="h-5 w-5 animate-pulse" />
                  </div>
                  <div>
                    <h3 className="text-sm font-bold">1.1.1.1 BGP Anycast DNS / CDN Simulyatori</h3>
                    <p className="text-[11px] text-slate-400">
                      Bitta IP-manzil butun dunyo bo'ylab e'lon qilinadi va BGP eng yaqin POP tugunini tanlaydi
                    </p>
                  </div>
                </div>
                <Button
                  variant="ghost"
                  size="icon"
                  className="h-7 w-7 text-slate-400 hover:text-white"
                  onClick={() => setShowAnycastModal(false)}
                >
                  ✕
                </Button>
              </div>

              {/* Joriy Anycast Ruxsati */}
              {anycastResolution && (
                <div className="rounded-xl bg-amber-950/20 border border-amber-500/30 p-3 flex items-center justify-between">
                  <div className="flex flex-col">
                    <span className="text-[10px] uppercase font-mono text-amber-400 tracking-wider">Mijoz so'rovi (DNS Query):</span>
                    <span className="font-bold text-sm text-white">
                      {CITY_PRESETS[anycastClientCity]?.uzName || 'Toshkent'} ➔ 1.1.1.1
                    </span>
                    <span className="text-xs text-slate-300">
                      Ulanadi: <strong className="text-cyan-300">{anycastResolution.node.cityName}</strong> ({anycastResolution.node.asNumber})
                    </span>
                  </div>
                  <div className="flex flex-col items-end">
                    <span className="text-[10px] text-slate-400">Ruxsat kechikishi:</span>
                    <span className="font-mono text-lg font-bold text-emerald-400">
                      {anycastResolution.rttMs} ms
                    </span>
                  </div>
                </div>
              )}

              {/* Anycast POP Tugunlari Ro'yxati va Failover Sinovi */}
              <div className="flex flex-col gap-2">
                <span className="text-xs font-semibold text-slate-300">Global Anycast POP Tugunlari (1.1.1.1):</span>
                <div className="grid grid-cols-1 sm:grid-cols-2 gap-2 text-xs">
                  {anycastNodes.map((node) => (
                    <div
                      key={node.cityId}
                      className={cn(
                        'flex items-center justify-between rounded-lg border p-2.5 transition-all',
                        node.active
                          ? 'border-slate-800 bg-slate-900/60'
                          : 'border-rose-500/40 bg-rose-950/20 text-slate-400'
                      )}
                    >
                      <div className="flex flex-col">
                        <span className="font-bold text-slate-200">{node.cityName}</span>
                        <span className="text-[10px] text-slate-400 font-mono">{node.asNumber}</span>
                        <span className="text-[10px] text-emerald-400 font-mono">Baza RTT: {node.baseRttMs}ms</span>
                      </div>
                      <Button
                        size="xs"
                        variant={node.active ? 'destructive' : 'default'}
                        className="h-7 text-[10.5px]"
                        onClick={() => toggleAnycastNode(node.cityId)}
                      >
                        {node.active ? '⚡ O\'chirish' : '🔧 Yoqish'}
                      </Button>
                    </div>
                  ))}
                </div>
              </div>

              <div className="flex justify-between items-center pt-2 border-t border-slate-800">
                <Button
                  size="xs"
                  variant={anycastActive ? 'secondary' : 'outline'}
                  className="text-xs"
                  onClick={() => setAnycastActive(!anycastActive)}
                >
                  {anycastActive ? "🌐 Lazer nurini o'chirish" : "🌐 Lazer nurini yoqish"}
                </Button>
                <Button
                  size="sm"
                  variant="outline"
                  className="text-xs"
                  onClick={() => setShowAnycastModal(false)}
                >
                  Yopish
                </Button>
              </div>
            </div>
          </div>
        )}
      </div>

      {/* ─── Pastki Holat Paneli (Footer Info Bar) ─── */}
      <div className="glass z-20 flex shrink-0 items-center justify-between border-t border-slate-800/80 bg-[#080d1a] px-3 py-1.5 text-[11px] font-mono text-slate-400">
        <div className="flex items-center gap-3">
          <span className="flex items-center gap-1.5">
            <span className="h-2 w-2 rounded-full bg-emerald-400 animate-pulse" />
            <span className="text-slate-300 font-semibold">Toshkent Core: UzIX 100G UP</span>
          </span>
          <span className="hidden sm:inline text-slate-600">|</span>
          <span className="hidden sm:inline">
            Yorug'lik tezligi (Tola): <strong className="text-cyan-400">204,192 km/s</strong> (~4.897 µs/km)
          </span>
        </div>

        <div className="flex items-center gap-3">
          <span>Faol tola: {cables.filter((c) => c.status === 'operational').length}/{cables.length}</span>
          <span className="text-slate-600">|</span>
          <span>BGP Anycast: <strong className="text-amber-400">{anycastResolution?.node.cityName || 'N/A'}</strong></span>
        </div>
      </div>
    </div>
  )
}
