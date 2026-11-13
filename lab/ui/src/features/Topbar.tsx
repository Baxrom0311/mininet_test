import { useEffect, useRef, useState } from 'react'
import {
  Activity,
  ArrowDownToLine,
  ArrowRightLeft,
  ArrowUpFromLine,
  BarChart3,
  ChevronDown,
  Cpu,
  Download,
  FilePlus2,
  Flame,
  FolderOpen,
  Globe,
  GraduationCap,
  LayoutGrid,
  Moon,
  Network,
  Play,
  Radio,
  Redo2,
  Save,
  Search,
  Shield,
  Square,
  StopCircle,
  Sun,
  Undo2,
  Upload,
  Zap,
} from 'lucide-react'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Dialog } from '@/components/ui/dialog'
import { Input } from '@/components/ui/input'
import { Tip } from '@/components/ui/tooltip'
import { toast } from '@/components/ui/toast'
import { api } from '@/lib/api'
import {
  emptyProject,
  loadProject,
  mutate,
  redo,
  running,
  saveProject,
  setActiveTab,
  startNet,
  stopNet,
  toggleTheme,
  undo,
  useStore,
} from '@/lib/store'
import type { Project } from '@/lib/types'
import { canvasApi } from './Canvas'
import { paletteState } from './CommandPalette'
import { converterModalState } from './TopologyConverterModal'
import { cn } from '@/lib/utils'
import { GEO_BLUEPRINTS } from '@/lib/geo'

export function Topbar() {
  const project = useStore((s) => s.project)
  const dirty = useStore((s) => s.dirty)
  const status = useStore((s) => s.status)
  const info = useStore((s) => s.info)
  const busy = useStore((s) => s.busy)
  const wsOk = useStore((s) => s.wsOk)
  const dark = useStore((s) => s.theme) === 'dark'
  const activeTab = useStore((s) => s.activeTab)
  const canUndo = useStore((s) => s.canUndo), canRedo = useStore((s) => s.canRedo)
  const [openDlg, setOpenDlg] = useState(false)
  const [projectMenuOpen, setProjectMenuOpen] = useState(false)
  const [capsOpen, setCapsOpen] = useState(false)
  const [moreMenuOpen, setMoreMenuOpen] = useState(false)
  const [chaosActive, setChaosActive] = useState(false)
  const [name, setName] = useState(project.name)
  const menuRef = useRef<HTMLDivElement>(null)
  const moreMenuRef = useRef<HTMLDivElement>(null)
  const capsRef = useRef<HTMLDivElement>(null)

  useEffect(() => {
    const checkChaos = async () => {
      try {
        const res = await api.get<any>('/api/chaos/status')
        if (res) setChaosActive(!!res.active)
      } catch {
        /* ignore */
      }
    }
    checkChaos()
    const timer = setInterval(checkChaos, 2500)
    return () => clearInterval(timer)
  }, [])

  const emergencyStopAll = async () => {
    try {
      await api.post('/api/chaos/stop', {})
      setChaosActive(false)
      toast("EMERGENCY STOP: Barcha xaos to'xtatildi, kabellar UP holatiga qaytarildi", 'ok')
    } catch (e: any) {
      toast(`Xato: ${e.message}`, 'error')
    }
  }

  useEffect(() => setName(project.name), [project.name])

  // Click outside to close menus
  useEffect(() => {
    const onDocClick = (e: MouseEvent) => {
      const target = e.target as Node
      if (menuRef.current && !menuRef.current.contains(target)) {
        setProjectMenuOpen(false)
      }
      if (moreMenuRef.current && !moreMenuRef.current.contains(target)) {
        setMoreMenuOpen(false)
      }
      if (capsRef.current && !capsRef.current.contains(target)) {
        setCapsOpen(false)
      }
    }
    document.addEventListener('mousedown', onDocClick)
    return () => document.removeEventListener('mousedown', onDocClick)
  }, [])

  const confirmDirty = () => !useStore.getState().dirty || confirm("Saqlanmagan o'zgarishlar bor. Davom etilsinmi?")

  const exportJson = () => {
    const a = document.createElement('a')
    a.href = URL.createObjectURL(new Blob([JSON.stringify(project, null, 2)], { type: 'application/json' }))
    a.download = (project.name || 'netlab') + '.json'
    a.click()
    setTimeout(() => URL.revokeObjectURL(a.href), 2000)
    setProjectMenuOpen(false)
  }

  const importJson = () => {
    if (running()) return toast("Avval tarmoqni to'xtating", 'warn')
    const f = document.createElement('input')
    f.type = 'file'
    f.accept = '.json,application/json'
    f.onchange = async () => {
      const file = f.files?.[0]
      if (!file) return
      try {
        const p = JSON.parse(await file.text())
        if (!p.devices) throw new Error('NetLab loyihasi emas')
        loadProject(p, true)
        setTimeout(canvasApi.fit, 50)
      } catch (e: any) {
        toast('Import: ' + e.message, 'error')
      }
    }
    f.click()
    setProjectMenuOpen(false)
  }

  const loadGeoBlueprint = async (bpKey: string) => {
    setProjectMenuOpen(false)
    if (running()) return toast("Avval tarmoqni to'xtating", 'warn')
    if (!confirmDirty()) return

    const bp = GEO_BLUEPRINTS[bpKey]
    if (!bp) return

    try {
      await api.post(`/api/geo/blueprints/${bpKey}/load`, {})
      loadProject(bp.get())
    } catch {
      loadProject(bp.get())
    }

    canvasApi.setGeoMode?.(true)
    setTimeout(canvasApi.fit, 60)
    toast(`${bp.title} yuklandi!`, 'ok')
  }

  const caps: [string, string][] = [
    ['mininet', 'Mininet'],
    ['ovs', 'OVS'],
    ['frr', 'FRR'],
    ['p4', 'BMv2'],
    ['p4c', 'p4c'],
    ['sdn', 'os-ken'],
    ['tcpdump', 'tcpdump'],
  ]

  const primaryTabs = [
    { id: 'canvas' as const, label: 'Topologiya', shortLabel: 'Topologiya', icon: Network, color: 'text-sky-400' },
    { id: 'telemetry' as const, label: 'L4 Telemetriya', shortLabel: 'Telemetriya', icon: Activity, color: 'text-emerald-400' },
    { id: 'security' as const, label: 'Xavfsizlik', shortLabel: 'Xavfsizlik', icon: Shield, color: 'text-rose-400' },
    { id: 'sdwan' as const, label: 'SD-WAN', shortLabel: 'SD-WAN', icon: Globe, color: 'text-cyan-400' },
    { id: 'routing' as const, label: 'SR & BGP Glass', shortLabel: 'SR & BGP', icon: Zap, color: 'text-amber-500' },
  ]

  const auxTabs = [
    { id: 'internet' as const, label: 'Internet Studio', icon: Globe, color: 'text-indigo-400' },
    { id: 'isp' as const, label: 'ISP Operator & City NOC', icon: Globe, color: 'text-cyan-400' },
    { id: 'ipam' as const, label: 'Subnet & VLSM', icon: Network, color: 'text-emerald-400' },
    { id: 'twin' as const, label: 'Raqamli Egizak', icon: Cpu, color: 'text-purple-400' },
    { id: 'chaos' as const, label: 'Chaos Studio', icon: Flame, color: 'text-rose-500' },
    { id: 'education' as const, label: 'NetAcad Grader', icon: GraduationCap, color: 'text-amber-400' },
    { id: 'results' as const, label: 'Tahlil & Natijalar', icon: BarChart3, color: 'text-amber-400' },
  ]

  const isAuxActive = auxTabs.some((t) => t.id === activeTab || (t.id === 'education' && activeTab === 'grader'))
  const curAuxTab = auxTabs.find((t) => t.id === activeTab || (t.id === 'education' && activeTab === 'grader'))

  return (
    <header className="glass relative z-30 flex h-11 shrink-0 items-center justify-between gap-2 md:gap-3 rounded-xl px-2.5 md:px-3.5 py-1.5 shadow-md max-w-full">
      {/* ─── Chap Qism: Brend, Loyiha Nomi va Loyiha Menyusi ─── */}
      <div className="flex shrink-0 items-center gap-1.5 md:gap-2.5">
        <div className="flex items-center gap-2 font-bold tracking-tight text-foreground select-none">
          <div className="grid h-7 w-7 place-items-center rounded-lg bg-primary text-primary-foreground shadow-sm">
            <Radio className="h-4 w-4" />
          </div>
          <span className="text-[14px] md:text-[15px] hidden sm:inline">NetLab</span>
        </div>

        <div className="flex items-center gap-1.5">
          <span
            className={cn('h-2 w-2 rounded-full bg-warning transition-opacity', !dirty && 'opacity-0')}
            title="Saqlanmagan o'zgarishlar"
          />
          <Input
            aria-label="Loyiha nomi"
            className="h-7 w-20 sm:w-28 xl:w-36 px-2 text-xs font-medium bg-background/50 border-border/60 hover:border-foreground/30 focus:border-foreground"
            value={name}
            onChange={(e) => setName(e.target.value)}
            onBlur={() => {
              const v = name.trim().replace(/[^A-Za-z0-9_-]/g, '_').slice(0, 40) || 'untitled'
              setName(v)
              if (v !== project.name) mutate((p) => { p.name = v })
            }}
          />
        </div>

        {/* Loyiha menyusi (Dropdown) */}
        <div className="relative" ref={menuRef}>
          <Button
            variant="ghost"
            size="sm"
            className="h-7 gap-1 px-2 text-xs font-medium text-muted-foreground hover:text-foreground"
            onClick={() => setProjectMenuOpen(!projectMenuOpen)}
          >
            <span>Loyiha</span>
            <ChevronDown className="h-3 w-3 opacity-60" />
          </Button>

          {projectMenuOpen && (
            <div className="glass absolute left-0 top-full mt-1.5 z-50 flex w-72 flex-col gap-0.5 rounded-lg border bg-popover/95 p-1 text-popover-foreground shadow-xl backdrop-blur-md animate-in fade-in-50 zoom-in-95">
              <button
                className="flex items-center gap-2 rounded-md px-2.5 py-1.5 text-xs text-left hover:bg-accent hover:text-foreground transition-colors"
                onClick={() => {
                  setProjectMenuOpen(false)
                  if (running()) return toast("Avval tarmoqni to'xtating", 'warn')
                  if (confirmDirty()) loadProject(emptyProject())
                }}
              >
                <FilePlus2 className="h-3.5 w-3.5 text-muted-foreground" /> Yangi loyiha
              </button>
              <button
                className="flex items-center gap-2 rounded-md px-2.5 py-1.5 text-xs text-left hover:bg-accent hover:text-foreground transition-colors"
                onClick={() => {
                  setProjectMenuOpen(false)
                  if (running()) return toast("Avval tarmoqni to'xtating", 'warn')
                  setOpenDlg(true)
                }}
              >
                <FolderOpen className="h-3.5 w-3.5 text-muted-foreground" /> Loyihani ochish…
              </button>
              <button
                className="flex items-center gap-2 rounded-md px-2.5 py-1.5 text-xs text-left hover:bg-accent hover:text-foreground transition-colors"
                onClick={() => {
                  setProjectMenuOpen(false)
                  saveProject().then(() => toast('Loyiha saqlandi', 'ok')).catch((e) => toast(e.message, 'error'))
                }}
              >
                <Save className="h-3.5 w-3.5 text-muted-foreground" /> Saqlash <span className="kbd ml-auto">Ctrl S</span>
              </button>

              <div className="my-1 h-px bg-border/60" />
              <div className="px-2 py-1 text-[10px] font-semibold uppercase tracking-wider text-muted-foreground flex items-center gap-1.5">
                <Globe className="h-3 w-3 text-cyan-400" />
                <span>Global Internet & NOC Shablonlari</span>
              </div>
              <button
                className="flex items-center gap-2.5 rounded-md px-2.5 py-1.5 text-xs text-left hover:bg-accent hover:text-foreground transition-colors group cursor-pointer"
                onClick={() => {
                  setProjectMenuOpen(false)
                  setActiveTab('internet')
                }}
              >
                <span className="text-sm">🌐</span>
                <div className="flex flex-col">
                  <span className="font-medium text-foreground">Global Internet Observatory</span>
                  <span className="text-[10px] text-muted-foreground">DNS Root, BGP, Subsea, TLS 1.3, Packet Journey</span>
                </div>
              </button>
              <button
                className="flex items-center gap-2.5 rounded-md px-2.5 py-1.5 text-xs text-left hover:bg-accent hover:text-foreground transition-colors group cursor-pointer"
                onClick={() => {
                  setProjectMenuOpen(false)
                  setActiveTab('isp')
                }}
              >
                <span className="text-sm">🌐</span>
                <div className="flex flex-col">
                  <span className="font-medium text-foreground">ISP Operator & City NOC Studio</span>
                  <span className="text-[10px] text-muted-foreground">Toshkent Yadrosi (64 nodes) va BGP Topshiriqlari</span>
                </div>
              </button>
              <button
                className="flex items-center gap-2.5 rounded-md px-2.5 py-1.5 text-xs text-left hover:bg-accent hover:text-foreground transition-colors group cursor-pointer"
                onClick={() => loadGeoBlueprint('tashkent_city_core')}
              >
                <span className="text-sm">🏙️</span>
                <div className="flex flex-col">
                  <span className="font-medium text-foreground">Toshkent Shahar Yadrosi (64 nodes)</span>
                  <span className="text-[10px] text-muted-foreground">11 tuman, Central DWDM ring, UzIX, 8 ISPs</span>
                </div>
              </button>
              <button
                className="flex items-center gap-2.5 rounded-md px-2.5 py-1.5 text-xs text-left hover:bg-accent hover:text-foreground transition-colors group cursor-pointer"
                onClick={() => loadGeoBlueprint('eurasia_tier1_magistral')}
              >
                <span className="text-sm">🌍</span>
                <div className="flex flex-col">
                  <span className="font-medium text-foreground">Yevroosiyo Tier-1 (128 nodes)</span>
                  <span className="text-[10px] text-muted-foreground">32 global hubs, Tier-1 ASes, subsea fibers</span>
                </div>
              </button>
              <button
                className="flex items-center gap-2.5 rounded-md px-2.5 py-1.5 text-xs text-left hover:bg-accent hover:text-foreground transition-colors group cursor-pointer"
                onClick={() => loadGeoBlueprint('uzbekistan_backbone')}
              >
                <span className="text-sm">🇺🇿</span>
                <div className="flex flex-col">
                  <span className="font-medium text-foreground">O'zbekiston Milliy Magistrali</span>
                  <span className="text-[10px] text-muted-foreground">UzIX + UZTELECOM AS28513</span>
                </div>
              </button>
              <button
                className="flex items-center gap-2.5 rounded-md px-2.5 py-1.5 text-xs text-left hover:bg-accent hover:text-foreground transition-colors group cursor-pointer"
                onClick={() => loadGeoBlueprint('global_transcontinental')}
              >
                <span className="text-sm">🌍</span>
                <div className="flex flex-col">
                  <span className="font-medium text-foreground">Global Qit'alararo Tier-1</span>
                  <span className="text-[10px] text-muted-foreground">DE-CIX, TAT-14, FASTER, Anycast</span>
                </div>
              </button>
              <button
                className="flex items-center gap-2.5 rounded-md px-2.5 py-1.5 text-xs text-left hover:bg-accent hover:text-foreground transition-colors group cursor-pointer"
                onClick={() => loadGeoBlueprint('city_ftth_gpon')}
              >
                <span className="text-sm">🏙️</span>
                <div className="flex flex-col">
                  <span className="font-medium text-foreground">Toshkent GPON / FTTH Tarmog'i</span>
                  <span className="text-[10px] text-muted-foreground">100G Metro, BNG, OLT, 1:32 Splitter</span>
                </div>
              </button>

              <div className="my-1 h-px bg-border/60" />
              <button
                className="flex items-center gap-2 rounded-md px-2.5 py-1.5 text-xs text-left hover:bg-accent hover:text-foreground transition-colors"
                onClick={exportJson}
              >
                <Download className="h-3.5 w-3.5 text-muted-foreground" /> Eksport (JSON)
              </button>
              <button
                className="flex items-center gap-2 rounded-md px-2.5 py-1.5 text-xs text-left hover:bg-accent hover:text-foreground transition-colors"
                onClick={importJson}
              >
                <Upload className="h-3.5 w-3.5 text-muted-foreground" /> Import (JSON)
              </button>
              <div className="my-1 h-px bg-border/60" />
              <button
                className="flex items-center gap-2 rounded-md px-2.5 py-1.5 text-xs text-left hover:bg-accent hover:text-foreground transition-colors"
                onClick={() => {
                  setProjectMenuOpen(false)
                  converterModalState.open('export')
                }}
              >
                <ArrowUpFromLine className="h-3.5 w-3.5 text-sky-400" /> Eksport (Clab / GraphML / DOT)
              </button>
              <button
                className="flex items-center gap-2 rounded-md px-2.5 py-1.5 text-xs text-left hover:bg-accent hover:text-foreground transition-colors"
                onClick={() => {
                  setProjectMenuOpen(false)
                  converterModalState.open('import')
                }}
              >
                <ArrowDownToLine className="h-3.5 w-3.5 text-emerald-400" /> Import (Clab / GraphML / DOT)
              </button>
            </div>
          )}
        </div>

        {/* Undo / Redo */}
        <div className="hidden xl:flex items-center">
          <Tip content="Bekor qilish (Ctrl+Z)">
            <Button variant="ghost" size="icon" className="h-7 w-7 text-muted-foreground" disabled={!canUndo} onClick={undo}>
              <Undo2 className="h-3.5 w-3.5" />
            </Button>
          </Tip>
          <Tip content="Qaytarish (Ctrl+Shift+Z)">
            <Button variant="ghost" size="icon" className="h-7 w-7 text-muted-foreground" disabled={!canRedo} onClick={redo}>
              <Redo2 className="h-3.5 w-3.5" />
            </Button>
          </Tip>
          <Tip content="Universal Topologiya Konverteri (Containerlab, GraphML, DOT)">
            <Button
              variant="ghost"
              size="icon"
              className="h-7 w-7 text-muted-foreground hover:text-foreground"
              onClick={() => converterModalState.open('export')}
            >
              <ArrowRightLeft className="h-3.5 w-3.5 text-primary" />
            </Button>
          </Tip>
        </div>
      </div>

      {/* ─── O'rta Qism: Asosiy Ishchi Fazolar (Workspace Switcher) ─── */}
      <div className="flex shrink min-w-0 items-center rounded-lg bg-muted/60 p-0.5 border border-border/40 shadow-inner overflow-x-auto no-scrollbar">
        {primaryTabs.map((tab) => {
          const active = activeTab === tab.id
          const Icon = tab.icon
          return (
            <button
              key={tab.id}
              onClick={() => setActiveTab(tab.id as any)}
              className={cn(
                'flex items-center gap-1.5 rounded-md px-2.5 md:px-3 py-1 text-xs font-medium transition-all shrink-0 whitespace-nowrap',
                active ? 'bg-background text-foreground shadow-sm font-semibold' : 'text-muted-foreground hover:text-foreground'
              )}
            >
              <Icon className={cn('h-3.5 w-3.5', tab.color)} />
              <span className="hidden xl:inline">{tab.label}</span>
              <span className="xl:hidden">{tab.shortLabel}</span>
            </button>
          )
        })}

        {/* 2xl va undan yuqori ekranlarda maxsus studiolarni to'g'ridan-to'g'ri ko'rsatish */}
        <div className="hidden 2xl:flex items-center">
          {auxTabs.map((tab) => {
            const active = activeTab === tab.id || (tab.id === 'education' && activeTab === 'grader')
            const Icon = tab.icon
            return (
              <button
                key={tab.id}
                onClick={() => setActiveTab(tab.id as any)}
                className={cn(
                  'flex items-center gap-1.5 rounded-md px-2.5 md:px-3 py-1 text-xs font-medium transition-all shrink-0 whitespace-nowrap',
                  active ? 'bg-background text-foreground shadow-sm font-semibold' : 'text-muted-foreground hover:text-foreground'
                )}
              >
                <Icon className={cn('h-3.5 w-3.5', tab.color, tab.id === 'chaos' && chaosActive && 'animate-pulse')} />
                <span>{tab.label}</span>
              </button>
            )
          })}
        </div>

        {/* 2xl dan kichik ekranlarda "Studiolar" ixcham menyusi */}
        <div className="relative 2xl:hidden shrink-0" ref={moreMenuRef}>
          <button
            onClick={() => setMoreMenuOpen(!moreMenuOpen)}
            className={cn(
              'flex items-center gap-1.5 rounded-md px-2.5 py-1 text-xs font-medium transition-all shrink-0 whitespace-nowrap',
              isAuxActive
                ? 'bg-background text-foreground shadow-sm font-semibold'
                : 'text-muted-foreground hover:text-foreground'
            )}
            title="Qo'shimcha maxsus studiolar"
          >
            {isAuxActive && curAuxTab ? (
              <>
                <curAuxTab.icon className={cn('h-3.5 w-3.5', curAuxTab.color, curAuxTab.id === 'chaos' && chaosActive && 'animate-pulse')} />
                <span>{curAuxTab.label}</span>
              </>
            ) : (
              <>
                <LayoutGrid className="h-3.5 w-3.5 text-muted-foreground" />
                <span>Studiolar</span>
              </>
            )}
            <ChevronDown className="h-3 w-3 opacity-60 ml-0.5" />
          </button>

          {moreMenuOpen && (
            <div className="glass absolute right-0 top-full mt-1.5 z-50 flex w-52 flex-col gap-0.5 rounded-lg border bg-popover/95 p-1 text-popover-foreground shadow-xl backdrop-blur-md animate-in fade-in-50 zoom-in-95 text-xs">
              <div className="px-2 py-1 text-[10px] font-semibold uppercase tracking-wider text-muted-foreground border-b border-border/40">
                Maxsus Studiolar
              </div>
              {auxTabs.map((tab) => {
                const active = activeTab === tab.id || (tab.id === 'education' && activeTab === 'grader')
                const Icon = tab.icon
                return (
                  <button
                    key={tab.id}
                    className={cn(
                      'flex items-center gap-2 rounded-md px-2.5 py-1.5 text-xs text-left transition-colors',
                      active
                        ? 'bg-accent text-foreground font-semibold'
                        : 'hover:bg-accent/60 hover:text-foreground text-muted-foreground'
                    )}
                    onClick={() => {
                      setActiveTab(tab.id as any)
                      setMoreMenuOpen(false)
                    }}
                  >
                    <Icon className={cn('h-3.5 w-3.5', tab.color, tab.id === 'chaos' && chaosActive && 'animate-pulse')} />
                    <span>{tab.label}</span>
                    {active && <span className="ml-auto h-1.5 w-1.5 rounded-full bg-primary" />}
                  </button>
                )
              })}
            </div>
          )}
        </div>
      </div>

      {/* ─── O'ng Qism: Simulyatsiya Boshqaruvi va Tizim Holati ─── */}
      <div className="flex shrink-0 items-center gap-1.5 md:gap-2">
        {busy && <span className="text-[11px] text-muted-foreground animate-pulse mr-1 hidden lg:inline">{busy}</span>}

        {chaosActive && (
          <Button
            size="xs"
            variant="destructive"
            className="h-7 px-2.5 text-xs font-bold animate-pulse shadow-sm shadow-rose-600/30 shrink-0"
            onClick={emergencyStopAll}
            title="Barcha xaosni darhol to'xtatish va barcha kabellarni tiklash"
          >
            <StopCircle className="h-3.5 w-3.5 mr-1" />
            <span className="hidden sm:inline">Chaos Stop</span>
          </Button>
        )}

        {/* Tizim Holati Pill (Hover/Click orqali qobiliyatlarni ko'rsatish) */}
        <div className="relative shrink-0" ref={capsRef}>
          <button
            onClick={() => setCapsOpen(!capsOpen)}
            className="flex items-center gap-1.5 rounded-full border border-border/70 bg-card/60 px-2.5 py-1 text-[11px] font-medium text-muted-foreground hover:border-foreground/30 hover:text-foreground transition-all shrink-0"
            title="Tizim qobiliyatlari va drayver ma'lumoti"
          >
            <span
              className={cn(
                'h-2 w-2 rounded-full',
                wsOk ? (info?.driver === 'real' ? 'bg-emerald-500 shadow-[0_0_6px_#10b981]' : 'bg-sky-400') : 'bg-destructive'
              )}
            />
            <span>{info?.driver === 'real' ? 'Mininet' : 'Demo'}</span>
          </button>

          {capsOpen && (
            <div
              className="glass absolute right-0 top-full mt-1.5 z-50 flex w-56 flex-col gap-1.5 rounded-lg border bg-popover/95 p-3 text-popover-foreground shadow-xl backdrop-blur-md text-xs animate-in fade-in-50"
            >
              <div className="flex items-center justify-between font-semibold border-b pb-1 text-foreground">
                <span>Drayver: {info?.driver || 'demo'}</span>
                <Badge variant={wsOk ? 'success' : 'destructive'} className="text-[9.5px]">
                  {wsOk ? 'Online' : 'Offline'}
                </Badge>
              </div>
              <div className="text-[11px] text-muted-foreground">Tizim qobiliyatlari:</div>
              <div className="flex flex-wrap gap-1">
                {caps.map(([k, l]) => (
                  <Badge key={k} variant={info?.capabilities?.[k] ? 'success' : 'outline'} className="text-[9.5px]">
                    {l}
                  </Badge>
                ))}
              </div>
            </div>
          )}
        </div>

        {/* Paket yozish (faqat tarmoq ishlaganda) */}
        {status.running && (
          <Button
            variant="outline"
            size="xs"
            className="h-7 text-[11px] shrink-0"
            onClick={async () => {
              try {
                useStore.setState({ status: await api.post('/api/net/capture', { on: !status.capture }) })
              } catch (e: any) {
                toast(e.message, 'error')
              }
            }}
          >
            Paketlar: {status.capture === false ? 'off' : 'on'}
          </Button>
        )}

        {/* Asosiy Simulyatsiya Tugmasi */}
        <Button
          size="sm"
          variant={status.running ? 'destructive' : 'default'}
          disabled={!!busy}
          onClick={() => (status.running ? stopNet() : startNet())}
          className={cn(
            'h-7 px-2.5 md:px-3 text-xs font-semibold shadow-sm transition-all shrink-0',
            !status.running && 'bg-emerald-600 hover:bg-emerald-500 text-white'
          )}
        >
          {status.running ? (
            <>
              <Square className="mr-1.5 h-3.5 w-3.5 fill-current" />
              <span>To'xtatish</span>
            </>
          ) : (
            <>
              <Play className="mr-1.5 h-3.5 w-3.5 fill-current" />
              <span>Ishga tushirish</span>
            </>
          )}
        </Button>

        {/* Qidiruv (Ctrl+K) */}
        <Tip content="Tezkor buyruqlar (Ctrl+K)">
          <Button
            variant="ghost"
            size="icon"
            className="h-7 w-7 text-muted-foreground hover:text-foreground shrink-0"
            onClick={() => paletteState.open(true)}
          >
            <Search className="h-3.5 w-3.5" />
          </Button>
        </Tip>

        {/* Mavzu (Kun / Tun) */}
        <Tip content={dark ? 'Kunduzgi mavzu' : 'Tungi mavzu'}>
          <Button
            variant="ghost"
            size="icon"
            className="h-7 w-7 text-muted-foreground hover:text-foreground shrink-0"
            onClick={toggleTheme}
          >
            {dark ? <Sun className="h-3.5 w-3.5" /> : <Moon className="h-3.5 w-3.5" />}
          </Button>
        </Tip>
      </div>

      <OpenProjectDialog open={openDlg} onClose={() => setOpenDlg(false)} confirmDirty={confirmDirty} />
    </header>
  )
}

function OpenProjectDialog({ open, onClose, confirmDirty }: { open: boolean; onClose: () => void; confirmDirty: () => boolean }) {
  const [list, setList] = useState<{ projects: { name: string; mtime: number }[]; examples: { name: string }[] } | null>(null)
  useEffect(() => {
    if (open) api.get('/api/projects').then(setList).catch((e) => toast(e.message, 'error'))
  }, [open])

  const pick = async (n: string, ex: boolean) => {
    if (!confirmDirty()) return
    try {
      const p = await api.get<Project>(`/api/projects/${encodeURIComponent(n)}${ex ? '?example=true' : ''}`)
      loadProject(p, ex)
      onClose()
      setTimeout(canvasApi.fit, 60)
    } catch (e: any) {
      toast(e.message, 'error')
    }
  }

  const Item = ({ n, sub, ex }: { n: string; sub: string; ex: boolean }) => (
    <button
      onClick={() => pick(n, ex)}
      className="flex items-center justify-between rounded-md border px-3 py-2 text-left text-sm transition-colors hover:border-foreground/40 hover:bg-accent"
    >
      <span className="font-medium">{n}</span>
      <span className="text-xs text-muted-foreground">{sub}</span>
    </button>
  )

  return (
    <Dialog open={open} onOpenChange={(o) => !o && onClose()} title="Loyihani ochish">
      <div className="flex max-h-[60vh] flex-col gap-1.5 overflow-auto p-1">
        {!!list?.examples.length && (
          <div className="px-1 text-[10.5px] font-semibold uppercase tracking-wider text-muted-foreground">
            Namunalar (Sanoat ssenariylari)
          </div>
        )}
        {list?.examples.map((p) => (
          <Item key={p.name} n={p.name} sub="namuna" ex />
        ))}
        <div className="mt-3 px-1 text-[10.5px] font-semibold uppercase tracking-wider text-muted-foreground">
          Mening loyihalarim
        </div>
        {!list?.projects.length && <div className="px-1 text-xs text-muted-foreground">hali saqlanmagan loyihalar yo'q</div>}
        {list?.projects.map((p) => (
          <Item key={p.name} n={p.name} sub={new Date(p.mtime * 1000).toLocaleString()} ex={false} />
        ))}
      </div>
    </Dialog>
  )
}
