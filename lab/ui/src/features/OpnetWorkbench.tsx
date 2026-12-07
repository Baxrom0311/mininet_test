import { useState } from 'react'
import { BarChart3, Boxes, FolderTree, ListChecks, Network, SlidersHorizontal, Workflow } from 'lucide-react'
import { Segmented } from '@/components/ui/tabs'
import { storage } from '@/lib/format'
import { backendMode, setBackendMode, type Backend } from '@/lib/opnet/client'
import { useStore } from '@/lib/store'
import { AttributesPanel } from './opnet/AttributesPanel'
import { PalettePanel } from './opnet/PalettePanel'
import { ResultsBrowser } from './opnet/ResultsBrowser'
import { ScenariosPanel } from './opnet/ScenariosPanel'
import { OriginBadge, useRegistry } from './opnet/shared'
import { StatisticsPanel } from './opnet/StatisticsPanel'
import { TopologyPanel } from './opnet/TopologyPanel'
import { TrafficPanel } from './opnet/TrafficPanel'

type Tab = 'scenarios' | 'statistics' | 'results' | 'topology' | 'attributes' | 'traffic' | 'palette'

/** OPNET Modeler workflow in the NetLab UI: project/scenario tree, Choose Results, Results Browser, Topology menu, attribute editor, traffic config, object palette. */
export function OpnetWorkbench() {
  const project = useStore((s) => s.project)
  const [tab, setTab] = useState<Tab>(storage.get<Tab>('netlab.opnet.tab', 'scenarios'))
  const reg = useRegistry()
  const names = Object.keys(project.scenarios)
  const [scenario, setScenario] = useState('')
  const sc = names.includes(scenario) ? scenario : names[0] || ''
  const [compare, setCompare] = useState<string[]>([])
  const [mode, setMode] = useState<Backend>(backendMode())
  const go = (t: Tab) => { setTab(t); storage.set('netlab.opnet.tab', t) }

  return (
    <div className="glass flex h-full min-h-0 flex-col gap-3 overflow-hidden rounded-xl p-3" data-testid="opnet-workbench">
      <div className="flex flex-wrap items-center gap-3">
        <h1 className="flex items-center gap-2 text-sm font-semibold"><Workflow className="size-4 text-primary" /> OPNET Workbench <span className="font-normal text-muted-foreground">Project: {project.name}</span></h1>
        <Segmented<Tab> value={tab} onChange={go} items={[
          { value: 'scenarios', label: <><FolderTree /> Scenarios</> },
          { value: 'statistics', label: <><ListChecks /> Choose Statistics</> },
          { value: 'results', label: <><BarChart3 /> Results Browser</> },
          { value: 'topology', label: <><Network /> Topology</> },
          { value: 'attributes', label: <><SlidersHorizontal /> Attributes</> },
          { value: 'traffic', label: <><Workflow /> Traffic</> },
          { value: 'palette', label: <><Boxes /> Palette</> },
        ]} />
        <span className="ml-auto flex items-center gap-2 text-xs text-muted-foreground">
          <OriginBadge origin={reg.origin} note={reg.note} />
          <select aria-label="OPNET backend mode" className="h-7 rounded border bg-background px-1.5 text-xs" value={mode} title="Feature flag for /api/opnet/v1: auto tries the backend then falls back to the built-in mock"
            onChange={(e) => { const m = e.target.value as Backend; setMode(m); setBackendMode(m); location.reload() }}>
            <option value="auto">backend: auto</option><option value="mock">backend: mock only</option><option value="real">backend: real only</option>
          </select>
        </span>
      </div>
      <div className="flex min-h-0 flex-1 flex-col overflow-hidden">
        {tab === 'scenarios' && <ScenariosPanel onCompare={(s) => { setCompare(s); go('results') }} />}
        {tab === 'statistics' && <StatisticsPanel reg={reg} scenario={sc} setScenario={setScenario} />}
        {tab === 'results' && <ResultsBrowser reg={reg} presetScenarios={compare} />}
        {tab === 'topology' && <TopologyPanel />}
        {tab === 'attributes' && <AttributesPanel />}
        {tab === 'traffic' && <TrafficPanel />}
        {tab === 'palette' && <PalettePanel />}
      </div>
    </div>
  )
}
