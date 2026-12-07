import { useEffect, useMemo, useState } from 'react'
import { Download } from 'lucide-react'
import { LineChart, type Series } from '@/components/charts'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Checkbox } from '@/components/ui/checkbox'
import { Select } from '@/components/ui/select'
import { DataTable, Section } from '@/components/ui/table'
import { Segmented } from '@/components/ui/tabs'
import { engineName, seriesColor } from '@/lib/format'
import { metaOf } from '@/lib/opnet/model'
import { statLabel } from '@/lib/opnet/registry'
import { applyMode, extractScalarOnly, extractVectors, scalarTable } from '@/lib/opnet/stats'
import type { CollectionMode, ScalarRow, StatDef } from '@/lib/opnet/types'
import { csvCell, downloadCsv } from '@/lib/results'
import { useStore } from '@/lib/store'
import type { RunResult } from '@/lib/types'
import { useRunHistory } from '../useRunHistory'
import { Empty, fmtNum, SourceBadge, useRunDetails, type RegistryState } from './shared'

type View = 'vector' | 'scalar' | 'compare'
type ModeChoice = 'probe' | 'all' | 'default'

export function ResultsBrowser({ reg, presetScenarios }: { reg: RegistryState; presetScenarios: string[] }) {
  const project = useStore((s) => s.project)
  const history = useRunHistory(project.name)
  const done = useMemo(() => history.runs.filter((r) => r.status === 'done'), [history.runs])
  const [selRuns, setSelRuns] = useState<string[]>([])
  const [view, setView] = useState<View>('vector')
  const [statId, setStatId] = useState('')
  const [modeChoice, setModeChoice] = useState<ModeChoice>('probe')
  const [hiddenObjs, setHiddenObjs] = useState<string[]>([])

  // "Compare results" from the scenario manager: pick the latest done run of each scenario
  useEffect(() => {
    if (!presetScenarios.length) return
    const ids = presetScenarios.map((sc) => [...done].filter((r) => r.scenario_name === sc).sort((a, b) => b.created - a.created)[0]?.run_id).filter(Boolean) as string[]
    if (ids.length) { setSelRuns(ids); if (ids.length > 1) setView('compare') }
  }, [presetScenarios.join('|'), done.length])

  useEffect(() => { if (!selRuns.length && done.length) setSelRuns([done[0].run_id]) }, [done.length])

  const { runs, error } = useRunDetails(project.name, selRuns)
  const byId = useMemo(() => Object.fromEntries(reg.stats.map((s) => [s.id, s])), [reg.stats])
  const vectorStats = useMemo(() => reg.stats.filter((s) => s.availability === 'available' && s.kind !== 'scalar'), [reg.stats])
  const present = useMemo(() => new Set(runs.flatMap((r) => vectorStats.filter((s) => extractVectors(r, s.id).length).map((s) => s.id))), [runs, vectorStats])
  const groups = useMemo(() => reg.registry.groups.map((g) => ({ ...g, stats: g.stats.filter((s) => vectorStats.includes(s)) })).filter((g) => g.stats.length), [reg.registry, vectorStats])
  useEffect(() => { if (!statId || !present.has(statId)) { const first = vectorStats.find((s) => present.has(s.id)); if (first) setStatId(first.id) } }, [present, statId, vectorStats])

  const def: StatDef | undefined = byId[statId]
  const modeFor = (run: RunResult): CollectionMode => {
    if (!def || modeChoice === 'all') return { capture: 'all' }
    if (modeChoice === 'default') return def.default_mode
    return metaOf(project).probes[run.scenario_name]?.find((p) => p.stat === def.id)?.mode || { capture: 'all' }
  }

  const series: Series[] = useMemo(() => {
    if (!def) return []
    const out: Series[] = []
    const multi = runs.length > 1
    for (const run of runs) {
      const mode = modeFor(run)
      for (const v of extractVectors(run, def.id)) {
        for (const r of applyMode(v.points, mode, run.duration || 0)) {
          const name = `${multi ? run.scenario_name + ' · ' : ''}${v.object}${r.derived ? ` [${r.derived}]` : ''}`
          if (hiddenObjs.includes(name)) continue
          out.push({ name, color: seriesColor(out.length), points: r.points.map((p) => ({ x: p.t, y: p.v })) })
        }
      }
    }
    return out
  }, [runs, def, modeChoice, hiddenObjs, project])

  const allNames = useMemo(() => {
    if (!def) return []
    const names: string[] = []
    for (const run of runs) for (const v of extractVectors(run, def.id)) names.push(`${runs.length > 1 ? run.scenario_name + ' · ' : ''}${v.object}`)
    return names
  }, [runs, def])

  // scalar table over all available stats (+ scalar-only) for every selected run
  const uniqueRows = useMemo(() => {
    const rows: (ScalarRow & { run: RunResult })[] = []
    for (const run of runs) {
      const vec = scalarTable(run, vectorStats.map((s) => s.id), (id) => byId[id]?.scope || 'node')
      for (const r of [...vec, ...extractScalarOnly(run)]) rows.push({ ...r, run })
    }
    return rows
  }, [runs, vectorStats, byId])

  const baseline = runs[0]
  const baseMean = (r: ScalarRow) => uniqueRows.find((x) => x.run === baseline && x.stat === r.stat && x.object === r.object)?.mean

  const exportCsv = () => {
    const head = ['run_id', 'scenario', 'engine', 'source', 'scope', 'statistic', 'object', 'unit', 'n', 'min', 'max', 'mean', 'std', 'last']
    const lines = [head, ...uniqueRows.map((r) => [r.run.run_id, r.run.scenario_name, r.run.engine, r.source, r.scope, r.stat, r.object, r.unit, r.n, r.min, r.max, r.mean, r.std, r.last])]
    downloadCsv(lines.map((l) => l.map(csvCell).join(',')).join('\r\n') + '\r\n', `${project.name}-scalars.csv`)
  }

  const toggleRun = (id: string, on: boolean) => setSelRuns((r) => (on ? [...r, id] : r.filter((x) => x !== id)))

  return (
    <div className="grid min-h-0 flex-1 grid-cols-[250px_1fr] gap-3 overflow-hidden">
      <div className="flex min-h-0 flex-col gap-3 overflow-auto">
        <Section title="Results (done runs)">
          <div className="max-h-56 overflow-auto p-2 text-xs" data-testid="opnet-run-list">
            {!done.length && <Empty>No completed runs. Collect results in the Scenarios tab.</Empty>}
            {done.map((r) => (
              <div key={r.run_id} className="flex items-center gap-1.5 py-0.5">
                <Checkbox checked={selRuns.includes(r.run_id)} onChange={(v) => toggleRun(r.run_id, v)} label={<span className="truncate"><b className="font-mono">{r.scenario_name}</b> <span className="text-muted-foreground">{engineName(r.engine)} · {new Date(r.created * 1000).toLocaleTimeString()}</span></span>} />
              </div>
            ))}
          </div>
        </Section>
        <Section title="Statistics">
          <div className="p-2 text-xs" data-testid="opnet-result-stats">
            {groups.map((g) => (
              <div key={g.group} className="mb-1.5">
                <p className="px-1 font-semibold">{g.group}</p>
                {g.stats.map((s) => (
                  <button key={s.id} disabled={!present.has(s.id)} onClick={() => { setStatId(s.id); setHiddenObjs([]) }}
                    className={`block w-full rounded px-2 py-0.5 text-left hover:bg-muted/50 disabled:opacity-40 ${statId === s.id ? 'bg-muted/70 font-medium' : ''}`}>
                    {s.name} <span className="text-muted-foreground">({s.unit})</span>
                  </button>
                ))}
              </div>
            ))}
          </div>
        </Section>
      </div>

      <div className="flex min-h-0 flex-col gap-3 overflow-auto">
        <div className="flex flex-wrap items-center gap-2">
          <Segmented<View> value={view} onChange={setView} items={[{ value: 'vector', label: 'Vector graph' }, { value: 'scalar', label: 'Scalar table' }, { value: 'compare', label: 'Compare scenarios' }]} />
          {view !== 'scalar' && (
            <div className="w-56"><Select ariaLabel="Collection mode applied" value={modeChoice} onChange={(v) => setModeChoice(v as ModeChoice)} options={[{ value: 'probe', label: 'mode: scenario probe' }, { value: 'default', label: 'mode: statistic default' }, { value: 'all', label: 'mode: all values' }]} /></div>
          )}
          {view === 'scalar' && <Button size="xs" variant="outline" onClick={exportCsv} disabled={!uniqueRows.length}><Download /> CSV</Button>}
          {runs.map((r) => <SourceBadge key={r.run_id} source={r.engine === 'mininet' ? 'measured' : r.engine === 'ns3' ? 'simulated' : 'analytic'} />).slice(0, 1)}
          {error && <span role="alert" className="text-xs text-destructive">{error}</span>}
        </div>

        {!runs.length ? <Empty>Select one or more runs on the left.</Empty> : view === 'scalar' ? (
          <Section title="Scalar data (min / max / mean / std per object)">
            <DataTable className="max-h-[60vh]" empty="No scalar data in the selected runs."
              columns={['Scenario', 'Statistic', 'Object', 'n', 'min', 'max', 'mean', 'std', 'last', 'source']}
              rows={uniqueRows.map((r) => [r.run.scenario_name, `${r.stat} (${r.unit})`, r.object, r.n, fmtNum(r.min), fmtNum(r.max), fmtNum(r.mean), fmtNum(r.std), fmtNum(r.last), <SourceBadge key="s" source={r.source} />])} />
          </Section>
        ) : (
          <>
            {def && (
              <Section title={<span>{statLabel(def)} {runs.length > 1 && <Badge variant="outline">{runs.length} scenarios</Badge>}</span>}>
                <div className="p-3" data-testid="opnet-chart">
                  {series.length ? <LineChart title={statLabel(def)} series={series} fmt={(v) => fmtNum(v)} xMax={Math.max(...runs.map((r) => r.duration || 0), 1)} markers /> : <Empty>No data for this statistic in the selected runs.</Empty>}
                  <div className="mt-2 flex flex-wrap gap-2 text-xs">
                    {allNames.map((n) => <Checkbox key={n} checked={!hiddenObjs.includes(n)} onChange={(v) => setHiddenObjs((h) => (v ? h.filter((x) => x !== n) : [...h, n]))} label={n} />)}
                  </div>
                  <p className="mt-2 text-[11px] text-muted-foreground">Up to 6 series are drawn. Values are the stored run data (source label above), reduced client-side by the chosen collection mode.</p>
                </div>
              </Section>
            )}
            {view === 'compare' && runs.length > 1 && (
              <Section title={`Scalar comparison vs baseline "${baseline?.scenario_name}"`}>
                <DataTable className="max-h-72" empty="Nothing to compare." columns={['Statistic', 'Object', ...runs.map((r) => r.scenario_name + ' (mean)'), 'Δ last vs baseline']}
                  rows={[...new Map(uniqueRows.filter((r) => !def || r.stat === def.id || r.scope === 'global').map((r) => [`${r.stat}|${r.object}`, r])).values()].map((r) => {
                    const cells = runs.map((run) => uniqueRows.find((x) => x.run === run && x.stat === r.stat && x.object === r.object)?.mean)
                    const b = baseMean(r), l = cells[cells.length - 1]
                    return [r.stat, r.object, ...cells.map((c) => fmtNum(c)), b != null && l != null && b !== 0 ? `${(((l - b) / Math.abs(b)) * 100).toFixed(1)}%` : '—']
                  })} />
              </Section>
            )}
            {view === 'compare' && runs.length < 2 && <Empty>Tick two or more runs (e.g. baseline and a duplicated scenario with a failed link) to compare.</Empty>}
          </>
        )}
      </div>
    </div>
  )
}
