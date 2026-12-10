import { Suspense, lazy, useEffect, useState } from 'react'
import { SlidersHorizontal } from 'lucide-react'
import { Button } from '@/components/ui/button'
import { Toaster, toast } from '@/components/ui/toast'
import { TooltipProvider } from '@/components/ui/tooltip'
import { api, formatApiError } from '@/lib/api'
import { connectEvents } from '@/lib/bus'
import { storage } from '@/lib/format'
import { converterModalState, paletteState } from '@/lib/modals'
import {
  emptyProject,
  loadProject,
  openWin,
  redo,
  removeDevice,
  removeDevices,
  removeLink,
  saveProject,
  setInspectorOpen,
  setMode,
  toggleInspector,
  toggleTheme,
  undo,
  useStore,
} from '@/lib/store'
import type { Info, Project } from '@/lib/types'
import { Canvas, canvasApi } from '@/features/Canvas'
import { Dock, logLocal } from '@/features/Dock'
import { Sidebar } from '@/features/Sidebar'
import { Topbar } from '@/features/Topbar'
import { cn } from '@/lib/utils'

const Inspector = lazy(() => import('@/features/Inspector').then((m) => ({ default: m.Inspector })))
const CommandPalette = lazy(() => import('@/features/CommandPalette').then((m) => ({ default: m.CommandPalette })))
const TopologyConverterModal = lazy(() => import('@/features/TopologyConverterModal').then((m) => ({ default: m.TopologyConverterModal })))

const DeviceWindow = lazy(() => import('@/features/DeviceWindow').then((m) => ({ default: m.DeviceWindow })))
const P4Window = lazy(() => import('@/features/CodeWindows').then((m) => ({ default: m.P4Window })))
const SdnWindow = lazy(() => import('@/features/CodeWindows').then((m) => ({ default: m.SdnWindow })))
const ScenarioWindow = lazy(() => import('@/features/ScenarioWindow').then((m) => ({ default: m.ScenarioWindow })))
const PDUInspectorWindow = lazy(() => import('@/features/PDUInspector').then((m) => ({ default: m.PDUInspectorWindow })))
const RoutingTableWindow = lazy(() => import('@/features/RoutingTableExplorer').then((m) => ({ default: m.RoutingTableWindow })))
const GuidedLabRunner = lazy(() => import('@/features/GuidedLabRunner').then((m) => ({ default: m.GuidedLabRunner })))
const ClusterCliWindow = lazy(() => import('@/features/ClusterCliDrawer').then((m) => ({ default: m.ClusterCliWindow })))
const TransportObservatory = lazy(() => import('@/features/TransportObservatory').then((m) => ({ default: m.TransportObservatory })))
const SecurityStudio = lazy(() => import('@/features/SecurityStudio').then((m) => ({ default: m.SecurityStudio })))
const DigitalTwinStudio = lazy(() => import('@/features/DigitalTwinStudio').then((m) => ({ default: m.DigitalTwinStudio })))
const SDWANStudio = lazy(() => import('@/features/SDWANStudio').then((m) => ({ default: m.SDWANStudio })))
const SubnetPlannerStudio = lazy(() => import('@/features/SubnetPlannerStudio').then((m) => ({ default: m.SubnetPlannerStudio })))
const ChaosStudio = lazy(() => import('@/features/ChaosStudio').then((m) => ({ default: m.ChaosStudio })))
const EducationStudio = lazy(() => import('@/features/EducationStudio').then((m) => ({ default: m.EducationStudio })))
const ISPOperatorStudio = lazy(() => import('@/features/ISPOperatorStudio').then((m) => ({ default: m.ISPOperatorStudio })))
const InternetObservatoryStudio = lazy(() => import('@/features/InternetObservatoryStudio').then((m) => ({ default: m.InternetObservatoryStudio })))
const ResultsWindow = lazy(() => import('@/features/ResultsWindow').then((m) => ({ default: m.ResultsWindow })))
const OpnetWorkbench = lazy(() => import('@/features/OpnetWorkbench').then((m) => ({ default: m.OpnetWorkbench })))
const RoutingStudio = lazy(() => import('@/features/RoutingStudio').then((m) => ({ default: m.RoutingStudio })))

function StudioFallback() {
  return <div className="grid h-full w-full place-items-center text-sm text-muted-foreground">Yuklanmoqda…</div>
}

function Windows() {
  const wins = useStore((s) => s.wins)
  if (!wins.length) return null
  return (
    <Suspense fallback={null}>
      {wins.map((w) =>
        w.kind === 'device' ? (
          <DeviceWindow key={w.id} win={w} />
        ) : w.kind === 'p4' ? (
          <P4Window key={w.id} win={w} />
        ) : w.kind === 'sdn' ? (
          <SdnWindow key={w.id} win={w} />
        ) : w.kind === 'scenario' ? (
          <ScenarioWindow key={w.id} win={w} />
        ) : w.kind === 'pdu' ? (
          <PDUInspectorWindow key={w.id} win={w} />
        ) : w.kind === 'telemetry' ? (
          <TransportObservatory key={w.id} win={w} />
        ) : w.kind === 'security' ? (
          <SecurityStudio key={w.id} win={w} />
        ) : w.kind === 'twin' ? (
          <DigitalTwinStudio key={w.id} win={w} />
        ) : w.kind === 'routing' ? (
          <RoutingTableWindow key={w.id} win={w} />
        ) : w.kind === 'sdwan' ? (
          <SDWANStudio key={w.id} win={w} />
        ) : w.kind === 'ipam' ? (
          <SubnetPlannerStudio key={w.id} win={w} />
        ) : w.kind === 'guided_lab' ? (
          <GuidedLabRunner key={w.id} win={w} />
        ) : w.kind === 'cluster_cli' ? (
          <ClusterCliWindow key={w.id} win={w} />
        ) : w.kind === 'chaos' ? (
          <ChaosStudio key={w.id} win={w} />
        ) : (w.kind === 'education' || (w.kind as any) === 'grader') ? (
          <EducationStudio key={w.id} win={w} />
        ) : w.kind === 'isp' ? (
          <ISPOperatorStudio key={w.id} win={w} />
        ) : w.kind === 'internet' ? (
          <InternetObservatoryStudio key={w.id} win={w} />
        ) : (
          <ResultsWindow key={w.id} win={w} />
        )
      )}
    </Suspense>
  )
}

function LazyModals() {
  const [mountPalette, setMountPalette] = useState(false)
  const [mountConverter, setMountConverter] = useState(false)

  useEffect(() => {
    const offPalette = paletteState.onMountRequest(() => setMountPalette(true))
    const offConverter = converterModalState.onMountRequest(() => setMountConverter(true))
    return () => {
      offPalette()
      offConverter()
    }
  }, [])

  return (
    <>
      {mountConverter && (
        <Suspense fallback={null}>
          <TopologyConverterModal />
        </Suspense>
      )}
      {mountPalette && (
        <Suspense fallback={null}>
          <CommandPalette onToggleTheme={toggleTheme} />
        </Suspense>
      )}
    </>
  )
}

function useKeys() {
  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      const st = useStore.getState()
      if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'k') {
        e.preventDefault()
        paletteState.open(true)
        return
      }
      if (e.key === 'Escape') {
        if (st.selection) {
          useStore.getState().selection && useStore.setState({ selection: null, inspectorOpen: false })
          return
        }
        if (st.mode !== 'select') {
          setMode('select')
          return
        }
      }
      const t = e.target as Element
      if (t.closest?.('input,textarea,select,[role=combobox],.xterm,[data-win],[role=dialog]')) return
      if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 's') {
        e.preventDefault()
        saveProject().catch((er) => toast(formatApiError(er, 'Saqlashda xatolik'), 'error'))
        return
      }
      if ((e.ctrlKey || e.metaKey) && (e.key.toLowerCase() === 'y' || (e.key.toLowerCase() === 'z' && e.shiftKey))) {
        e.preventDefault()
        redo()
        return
      }
      if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'z') {
        e.preventDefault()
        undo()
        return
      }
      if (e.ctrlKey || e.metaKey || e.altKey) return
      const k = e.key.toLowerCase()
      if (k === 'v') setMode('select')
      else if (k === 'c') setMode('link')
      else if (k === 'p') setMode('ping')
      else if (k === 'd') setMode('delete')
      else if (k === 'f') canvasApi.fit()
      else if ((k === 'delete' || k === 'backspace') && st.selection) {
        e.preventDefault()
        if (st.selection.kind === 'device') removeDevice(st.selection.id)
        else if (st.selection.kind === 'link') removeLink(st.selection.id)
        else if (st.selection.kind === 'multi') removeDevices(st.selection.ids)
      } else if (k === 'enter' && st.selection?.kind === 'device') {
        openWin('device', st.selection.id)
      }
    }
    const onUnload = (e: BeforeUnloadEvent) => {
      if (useStore.getState().dirty) {
        e.preventDefault()
        e.returnValue = ''
      }
    }
    addEventListener('keydown', onKey)
    addEventListener('beforeunload', onUnload)
    return () => {
      removeEventListener('keydown', onKey)
      removeEventListener('beforeunload', onUnload)
    }
  }, [])
}

export default function App() {
  const [ready, setReady] = useState<'loading' | 'ok' | string>('loading')
  const [dockCollapsed, setDockCollapsed] = useState(true)
  const activeTab = useStore((s) => s.activeTab)
  const inspectorOpen = useStore((s) => s.inspectorOpen)
  const selection = useStore((s) => s.selection)
  const running = useStore((s) => s.status.running)

  useKeys()

  useEffect(() => {
    ;(async () => {
      try {
        const templatesPromise = api.get('/api/templates').then((templates) => {
          useStore.setState({ templates })
        }).catch(() => {})
        const info = await api.get<Info>('/api/info')
        useStore.setState({ info, status: info.status })
        let live: Project | null = null
        if (info.status.running) {
          try {
            live = (await api.get('/api/net/project')).project
          } catch {
            /* */
          }
        }
        const draft = storage.get<Project | null>('netlab.draft', null)
        if (live) loadProject(live, true)
        else loadProject(draft?.devices ? draft : emptyProject(), !!draft)
        connectEvents()
        setReady('ok')
        if (!Object.keys(useStore.getState().project.devices).length) {
          logLocal('info', 'Boshlash: "Loyiha" → Ochish yoki namunani tanlang.')
        }
        void templatesPromise
      } catch (e: unknown) {
        setReady("Backend bilan aloqa yo'q: " + formatApiError(e, 'Ulanish xatosi'))
      }
    })()
  }, [])

  // Agar tarmoq ishga tushsa, dockni avtomatik ochish
  useEffect(() => {
    if (running) setDockCollapsed(false)
  }, [running])

  if (ready !== 'ok') {
    return <div className="grid h-full place-items-center text-sm text-muted-foreground">{ready === 'loading' ? 'Yuklanmoqda…' : ready}</div>
  }

  const isInspectorVisible = inspectorOpen || !!selection

  return (
    <TooltipProvider>
      <div className="flex h-full w-full flex-col gap-2.5 p-2.5 overflow-hidden bg-background">
        {/* Yuqori Panel (Header) */}
        <Topbar />

        {/* Asosiy Ishchi Hudud (Workspace Stage) */}
        <div className="flex-1 min-h-0 w-full overflow-hidden">
          {activeTab !== 'canvas' ? (
            <Suspense fallback={<StudioFallback />}>
              {activeTab === 'telemetry' ? (
                <TransportObservatory />
              ) : activeTab === 'security' ? (
                <SecurityStudio />
              ) : activeTab === 'sdwan' ? (
                <SDWANStudio />
              ) : activeTab === 'chaos' ? (
                <ChaosStudio />
              ) : activeTab === 'twin' ? (
                <DigitalTwinStudio />
              ) : activeTab === 'ipam' ? (
                <SubnetPlannerStudio />
              ) : (activeTab === 'education' || activeTab === 'grader') ? (
                <EducationStudio />
              ) : activeTab === 'results' ? (
                <ResultsWindow />
              ) : activeTab === 'opnet' ? (
                <OpnetWorkbench />
              ) : activeTab === 'routing' ? (
                <RoutingStudio />
              ) : activeTab === 'isp' ? (
                <ISPOperatorStudio />
              ) : activeTab === 'internet' ? (
                <InternetObservatoryStudio />
              ) : null}
            </Suspense>
          ) : (
            // Topologiya Kanvasi (Maksimal Kenglik va Qulaylik)
            <div className="flex h-full w-full gap-2.5 overflow-hidden">
              {/* Chap Asboblar Paneli (Yig'iluvchi) */}
              <Sidebar />

              {/* Markaziy Kanvas va Pastki Paket/Hodisa Dock */}
              <div className="flex flex-1 min-h-0 min-w-0 flex-col gap-2.5 overflow-hidden">
                <main className="glass relative flex-1 min-h-0 overflow-hidden rounded-xl">
                  <Canvas />

                  {/* Agar Inspektor yopiq bo'lsa, uni ochish uchun o'ng burchakdagi qulay tugma */}
                  {!isInspectorVisible && (
                    <Button
                      variant="outline"
                      size="xs"
                      onClick={toggleInspector}
                      className="absolute right-3 top-3 h-7 gap-1.5 bg-card/80 text-[11px] shadow-sm backdrop-blur"
                      title="Loyiha va sozlamalar inspektori"
                    >
                      <SlidersHorizontal className="h-3.5 w-3.5 text-muted-foreground" />
                      <span>Inspektor</span>
                    </Button>
                  )}
                </main>

                {/* Pastki Paketlar va Hodisalar Konsoli (Dock) */}
                <div className={cn('shrink-0 transition-all duration-200', dockCollapsed ? 'h-9' : 'h-64')}>
                  <Dock collapsed={dockCollapsed} onToggle={() => setDockCollapsed(!dockCollapsed)} />
                </div>
              </div>

              {/* O'ng Inspektor (Faqat element tanlanganda yoki foydalanuvchi ochganda) */}
              {isInspectorVisible && (
                <div className="shrink-0 h-full">
                  <Suspense fallback={null}>
                    <Inspector onClose={() => setInspectorOpen(false)} />
                  </Suspense>
                </div>
              )}
            </div>
          )}
        </div>
      </div>

      <Windows />
      <LazyModals />
      <Toaster />
    </TooltipProvider>
  )
}
