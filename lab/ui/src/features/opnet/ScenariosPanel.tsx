import { useEffect, useMemo, useState } from 'react'
import { BarChart3, ChevronDown, ChevronRight, Copy, FolderTree, GitCompare, Loader2, Pencil, Play, Plus, Trash2 } from 'lucide-react'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Checkbox } from '@/components/ui/checkbox'
import { Input } from '@/components/ui/input'
import { Select } from '@/components/ui/select'
import { DataTable, Section } from '@/components/ui/table'
import { toast } from '@/components/ui/toast'
import { api, formatApiError } from '@/lib/api'
import { storage } from '@/lib/format'
import { deleteScenario, diffScenarios, duplicateScenario, newScenario, renameScenario, scenarioRows, SCENARIO_NAME_RE } from '@/lib/opnet/model'
import { mutate, openWin, useStore } from '@/lib/store'
import { statusLabel } from '@/lib/results'
import { useRunHistory } from '../useRunHistory'
import { Empty } from './shared'

type Engine = { id: string; label: string; available: boolean }

export function ScenariosPanel({ onCompare }: { onCompare: (scenarios: string[]) => void }) {
  const project = useStore((s) => s.project)
  const dirty = useStore((s) => s.dirty)
  const history = useRunHistory(project.name)
  const rows = useMemo(() => scenarioRows(project, history.runs as any), [project, history.runs])
  const [picked, setPicked] = useState<string[]>([])
  const [open, setOpen] = useState(true)
  const [renaming, setRenaming] = useState<{ from: string; to: string } | null>(null)
  const [engines, setEngines] = useState<Engine[]>([])
  const [engine, setEngine] = useState<string>(storage.get('netlab.engine', 'analytic'))
  const [busy, setBusy] = useState('')
  const [newName, setNewName] = useState('')

  useEffect(() => {
    api.get<{ engines: Engine[] }>('/api/engines').then((r) => {
      setEngines(r.engines)
      setEngine((v) => (r.engines.some((e) => e.id === v && e.available) ? v : r.engines.find((e) => e.available)?.id || 'analytic'))
    }).catch(() => {})
  }, [])

  useEffect(() => setPicked((p) => p.filter((n) => project.scenarios[n])), [project.scenarios])

  const toggle = (n: string, on: boolean) => setPicked((p) => (on ? [...p, n] : p.filter((x) => x !== n)))
  const names = Object.keys(project.scenarios)
  const diff = picked.length === 2 ? diffScenarios(project, picked[0], picked[1]) : null

  const duplicate = (from: string) => {
    let made: string | null = null
    mutate((p) => { made = duplicateScenario(p, from) })
    if (made) toast(`Duplicated "${from}" -> "${made}" (everything except results)`, 'ok')
  }
  const rename = () => {
    if (!renaming) return
    if (!SCENARIO_NAME_RE.test(renaming.to)) { toast('Name: letters, digits, _ and - (1-32)', 'error'); return }
    let ok = false
    mutate((p) => { ok = renameScenario(p, renaming.from, renaming.to) })
    if (!ok) toast('Name already exists', 'error')
    setRenaming(null)
  }
  const collect = async (list: string[]) => {
    if (dirty) toast('Unsaved changes are sent with the run request (the run uses the current project)', 'info')
    for (const name of list) {
      setBusy(name)
      try {
        const r = await api.post<{ run_id: string }>('/api/runs', { project, scenario: name, engine })
        toast(`${name}: run ${r.run_id} queued`, 'ok')
      } catch (e) {
        toast(`${name}: ${formatApiError(e, 'run failed')}`, 'error')
      }
    }
    setBusy('')
    history.refresh()
  }

  return (
    <div className="grid min-h-0 flex-1 grid-cols-[240px_1fr] gap-3 overflow-hidden">
      {/* Project / scenario tree (Project Editor: project -> scenarios) */}
      <Section title={<span className="flex items-center gap-1.5"><FolderTree className="size-3.5" /> Project tree</span>} className="overflow-auto" >
        <div className="p-2 text-xs" data-testid="opnet-tree">
          <button className="flex w-full items-center gap-1 rounded px-1.5 py-1 text-left font-semibold hover:bg-muted/50" onClick={() => setOpen(!open)}>
            {open ? <ChevronDown className="size-3.5" /> : <ChevronRight className="size-3.5" />} Project: {project.name}
          </button>
          {open && (
            <ul className="ml-3 border-l pl-2">
              {names.map((n) => {
                const row = rows.find((r) => r.name === n)
                return (
                  <li key={n} className="group flex items-center gap-1 rounded px-1.5 py-1 hover:bg-muted/50">
                    <span className="flex-1 truncate font-mono" title={n}>{n}</span>
                    {!!row?.results && <Badge variant="outline" title="completed runs">{row.results}</Badge>}
                    <button aria-label={`Open scenario editor ${n}`} className="opacity-60 hover:opacity-100" onClick={() => openWin('scenario', n)}><Pencil className="size-3" /></button>
                  </li>
                )
              })}
              {!names.length && <li className="px-1.5 py-1 text-muted-foreground">No scenarios yet</li>}
            </ul>
          )}
          <p className="mt-3 px-1.5 text-[11px] text-muted-foreground">
            Workflow (OPNET): baseline scenario, then duplicate, edit (fail a link, raise traffic), collect results for all, then compare.
          </p>
        </div>
      </Section>

      {/* Manage Scenarios */}
      <div className="flex min-h-0 flex-col gap-3 overflow-auto">
        <Section
          title="Manage Scenarios"
          right={
            <div className="flex items-center gap-1.5">
              <Input aria-label="New scenario name" className="h-7 w-32 text-xs" placeholder="new name" value={newName} onChange={(e) => setNewName(e.target.value)} />
              <Button size="xs" variant="outline" onClick={() => {
                let ok = false
                mutate((p) => { ok = newScenario(p, newName.trim()) })
                if (ok) setNewName(''); else toast('Invalid or duplicate name', 'error')
              }}><Plus /> New</Button>
            </div>
          }
        >
          <DataTable
            empty="No scenarios. Create one, or open the scenario editor."
            columns={['', '#', 'Scenario Name', 'Duration (s)', 'Apps', 'Events', 'Statistics', 'Results', 'Last run', '']}
            rows={rows.map((r, i) => [
              <Checkbox key="c" checked={picked.includes(r.name)} onChange={(v) => toggle(r.name, v)} label={<span className="sr-only">select {r.name}</span>} />,
              i + 1,
              renaming?.from === r.name
                ? <span key="n" className="flex gap-1"><Input autoFocus aria-label="Rename scenario" className="h-6 w-32 text-xs" value={renaming.to} onChange={(e) => setRenaming({ from: r.name, to: e.target.value })} onKeyDown={(e) => { if (e.key === 'Enter') rename(); if (e.key === 'Escape') setRenaming(null) }} /><Button size="xs" onClick={rename}>OK</Button></span>
                : <button key="n" className="font-mono hover:underline" title="Click to rename" onClick={() => setRenaming({ from: r.name, to: r.name })}>{r.name}</button>,
              <Input key="d" aria-label={`Duration of ${r.name}`} type="number" min={1} className="h-6 w-20 text-xs" value={r.duration}
                onChange={(e) => { const v = Number(e.target.value); if (v > 0) mutate((p) => { p.scenarios[r.name].duration = v }) }} />,
              r.apps, r.events, r.probes || '—', r.results || '—',
              r.last_status ? <Badge key="s" variant={r.last_status === 'done' ? 'success' : 'outline'}>{statusLabel(r.last_status)}</Badge> : '—',
              <span key="a" className="flex gap-0.5">
                <Button size="icon" variant="ghost" className="size-6" aria-label={`Duplicate ${r.name}`} title="Duplicate Scenario (copies everything except results)" onClick={() => duplicate(r.name)}><Copy className="size-3.5" /></Button>
                <Button size="icon" variant="ghost" className="size-6" aria-label={`Collect results ${r.name}`} title="Collect Results (run)" disabled={!!busy} onClick={() => collect([r.name])}>{busy === r.name ? <Loader2 className="size-3.5 animate-spin" /> : <Play className="size-3.5" />}</Button>
                <Button size="icon" variant="ghost" className="size-6" aria-label={`Delete ${r.name}`} title="Delete scenario (results are kept)" disabled={names.length < 2} onClick={() => { if (confirm(`Delete scenario "${r.name}"?`)) mutate((p) => deleteScenario(p, r.name)) }}><Trash2 className="size-3.5" /></Button>
              </span>,
            ])}
          />
          <div className="flex flex-wrap items-center gap-2 border-t p-2.5 text-xs">
            <span className="text-muted-foreground">Engine</span>
            <div className="w-56"><Select ariaLabel="Engine" value={engine} onChange={(v) => { setEngine(v); storage.set('netlab.engine', v) }} options={(engines.length ? engines : [{ id: 'analytic', label: 'analytic', available: true }]).map((e) => ({ value: e.id, label: e.label, disabled: !e.available }))} /></div>
            <Button size="xs" disabled={!picked.length || !!busy} onClick={() => collect(picked)}><Play /> Collect results ({picked.length})</Button>
            <Button size="xs" variant="outline" disabled={!names.length || !!busy} onClick={() => collect(names)}>Collect all</Button>
            <Button size="xs" variant="outline" disabled={!picked.length} onClick={() => onCompare(picked)}><BarChart3 /> Compare results</Button>
            <span className="text-muted-foreground">Changes apply immediately (Ctrl+Z undoes); OPNET applies them on OK.</span>
          </div>
        </Section>

        <Section title={<span className="flex items-center gap-1.5"><GitCompare className="size-3.5" /> Object / Attribute Difference Report</span>}>
          {picked.length !== 2 ? <Empty>Tick exactly two scenarios above to compare their definitions (apps compared by id).</Empty> : (
            <div data-testid="opnet-diff">
              <p className="px-3 pt-2 text-xs"><b className="font-mono">{picked[0]}</b> vs <b className="font-mono">{picked[1]}</b> — {diff!.length ? `${diff!.length} difference(s)` : 'identical'}</p>
              <DataTable empty="Scenarios are identical." columns={['Path', 'Change', picked[0], picked[1]]} rows={diff!.map((d) => [d.path, d.kind, d.a === undefined ? '—' : JSON.stringify(d.a), d.b === undefined ? '—' : JSON.stringify(d.b)])} />
            </div>
          )}
        </Section>
      </div>
    </div>
  )
}
