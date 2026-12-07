import { useEffect, useMemo, useRef, useState } from 'react'
import { ChevronDown, ChevronRight, Info } from 'lucide-react'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Checkbox } from '@/components/ui/checkbox'
import { Field, Input } from '@/components/ui/input'
import { Select } from '@/components/ui/select'
import { Section } from '@/components/ui/table'
import { toast } from '@/components/ui/toast'
import { pushProbes } from '@/lib/opnet/client'
import { metaOf, setProbes } from '@/lib/opnet/model'
import { statLabel } from '@/lib/opnet/registry'
import type { BucketMode, CaptureMode, CollectionMode, Probe, StatDef } from '@/lib/opnet/types'
import { mutate, useStore } from '@/lib/store'
import { cn } from '@/lib/utils'
import { Empty, linkLabel, type RegistryState } from './shared'

const CAPTURE: { value: CaptureMode; label: string }[] = [
  { value: 'all', label: 'all values' }, { value: 'sample', label: 'sample' }, { value: 'bucket', label: 'bucket (default)' }, { value: 'glitch', label: 'glitch removal' },
]
const BUCKET: { value: BucketMode; label: string }[] = [
  { value: 'max', label: 'max value' }, { value: 'min', label: 'min value' }, { value: 'sum', label: 'sum' }, { value: 'count', label: 'count' },
  { value: 'mean', label: 'sample mean' }, { value: 'time_avg', label: 'time average' }, { value: 'sum_per_time', label: 'sum / time' }, { value: 'summary', label: 'summary (mean/min/max/std)' },
]

export const describeMode = (m: CollectionMode) =>
  m.capture === 'all' ? 'all values' : m.capture === 'glitch' ? 'glitch removal'
    : `${m.capture}${m.capture === 'bucket' ? ` ${m.bucket ?? 'mean'}` : ''} ${m.every ? `every ${m.every.kind === 'seconds' ? `${m.every.n} s` : m.every.kind === 'values' ? `${m.every.n} values` : `(total ${m.every.n})`}` : ''}`.trim()

export function StatisticsPanel({ reg, scenario, setScenario }: { reg: RegistryState; scenario: string; setScenario: (s: string) => void }) {
  const project = useStore((s) => s.project)
  const names = Object.keys(project.scenarios)
  const probes: Probe[] = metaOf(project).probes[scenario] || []
  const [openGroups, setOpenGroups] = useState<Record<string, boolean>>({ 'Traffic Sink': true, 'point-to-point': true })
  const [sel, setSel] = useState<string>('')
  const timer = useRef<ReturnType<typeof setTimeout>>()
  const byId = useMemo(() => Object.fromEntries(reg.stats.map((s) => [s.id, s])), [reg.stats])

  const write = (next: Probe[]) => {
    mutate((p) => setProbes(p, scenario, next))
    clearTimeout(timer.current)
    timer.current = setTimeout(() => { void pushProbes(project.name, scenario, next) }, 400)
  }
  useEffect(() => () => clearTimeout(timer.current), [])

  const enabled = (id: string) => probes.some((p) => p.stat === id)
  const available = (s: StatDef) => s.availability === 'available'
  const toggle = (s: StatDef, on: boolean) => {
    if (!available(s)) return
    if (on) write([...probes.filter((p) => p.stat !== s.id), { stat: s.id, object: '*', mode: s.default_mode }])
    else write(probes.filter((p) => p.stat !== s.id))
    setSel(s.id)
  }
  const toggleGroup = (stats: StatDef[], on: boolean) => {
    const ids = stats.filter(available).map((s) => s.id)
    const rest = probes.filter((p) => !ids.includes(p.stat))
    write(on ? [...rest, ...stats.filter(available).map((s) => probes.find((p) => p.stat === s.id) || { stat: s.id, object: '*', mode: s.default_mode })] : rest)
  }
  const patch = (id: string, fn: (p: Probe) => Probe) => write(probes.map((p) => (p.stat === id ? fn(p) : p)))

  const cur = sel ? probes.find((p) => p.stat === sel) : undefined
  const curDef = sel ? byId[sel] : undefined

  const objectsFor = (s: StatDef): string[] => {
    if (s.scope === 'link') return Object.entries(project.links).map(([id, l]) => linkLabel(id, l))
    if (s.scope === 'node') return Object.keys(project.devices)
    if (s.scope === 'flow') return (project.scenarios[scenario]?.apps || []).map((a) => a.id)
    return []
  }

  if (!names.length) return <Empty>Create a scenario first (Scenarios tab).</Empty>
  return (
    <div className="grid min-h-0 flex-1 grid-cols-[minmax(300px,1fr)_minmax(300px,380px)] gap-3 overflow-hidden">
      <Section title="Choose Results" className="flex min-h-0 flex-col overflow-hidden" right={
        <span className="flex items-center gap-1.5">
          <div className="w-40"><Select ariaLabel="Scenario" value={scenario} onChange={setScenario} options={names.map((n) => ({ value: n, label: n }))} /></div>
          <Button size="xs" variant="outline" onClick={() => write([])} disabled={!probes.length}>Clear</Button>
        </span>
      }>
        <div className="min-h-0 flex-1 overflow-auto p-2 text-xs" role="tree" aria-label="Choose Results" data-testid="opnet-stat-tree">
          <p className="px-1 pb-2 text-muted-foreground">Everything is off by default (as in OPNET); a ticked statistic becomes a probe stored in the project. Planned statistics have no NetLab collector yet.</p>
          {reg.registry.groups.map((g) => {
            const avail = g.stats.filter(available)
            const n = avail.filter((s) => enabled(s.id)).length
            const open = openGroups[g.group]
            return (
              <div key={g.group} role="treeitem" aria-expanded={!!open}>
                <div className="flex items-center gap-1.5 rounded px-1 py-0.5 hover:bg-muted/40">
                  <button aria-label={`${open ? 'Collapse' : 'Expand'} ${g.group}`} onClick={() => setOpenGroups({ ...openGroups, [g.group]: !open })}>{open ? <ChevronDown className="size-3.5" /> : <ChevronRight className="size-3.5" />}</button>
                  <Checkbox checked={!!avail.length && n === avail.length} disabled={!avail.length} onChange={(v) => toggleGroup(g.stats, v)} label={<span className="font-semibold text-foreground">{g.group}</span>} />
                  {n > 0 && n < avail.length && <span className="text-[10px] text-muted-foreground" title="partially selected">● {n}/{avail.length}</span>}
                </div>
                {open && g.stats.map((s) => (
                  <div key={s.id} role="treeitem" aria-selected={sel === s.id} className={cn('ml-6 flex items-center gap-2 rounded px-1 py-0.5 hover:bg-muted/40', sel === s.id && 'bg-muted/60', !available(s) && 'opacity-50')}>
                    <Checkbox checked={enabled(s.id)} disabled={!available(s)} onChange={(v) => toggle(s, v)} />
                    <button className="flex-1 text-left" onClick={() => setSel(s.id)}>{s.name} <span className="text-muted-foreground">({s.unit})</span></button>
                    <Badge variant="outline">{s.scope}</Badge>
                    {!available(s) && <Badge variant="outline" title="No NetLab collector yet (see port-ui.md)">planned</Badge>}
                  </div>
                ))}
              </div>
            )
          })}
        </div>
        <div className="border-t px-3 py-1.5 text-xs text-muted-foreground">{probes.length} statistic(s) enabled for <b className="font-mono">{scenario}</b></div>
      </Section>

      <Section title="Change Collection Mode" className="overflow-auto">
        {!curDef ? <Empty>Select a statistic in the tree to see its description and collection mode.</Empty> : (
          <div className="space-y-3 p-3 text-xs" data-testid="opnet-mode">
            <div>
              <p className="font-mono text-[12px]">{statLabel(curDef)}</p>
              <p className="mt-1 flex gap-1.5 text-muted-foreground"><Info className="mt-0.5 size-3.5 shrink-0" />{curDef.description || 'No description.'}</p>
            </div>
            {!cur ? <p className="text-muted-foreground">Not enabled. Tick the statistic to collect it. Default mode: <b>{describeMode(curDef.default_mode)}</b>.</p> : (
              <>
                <Field label="Object">
                  <Select ariaLabel="Object" value={cur.object} onChange={(v) => patch(cur.stat, (p) => ({ ...p, object: v }))}
                    options={[{ value: '*', label: curDef.scope === 'global' ? 'scenario-wide (global)' : `all ${curDef.scope}s` }, ...objectsFor(curDef).map((o) => ({ value: o.split(':')[0], label: o }))]} />
                </Field>
                <Field label="Capture mode">
                  <Select ariaLabel="Capture mode" value={cur.mode.capture} options={CAPTURE} onChange={(v) => patch(cur.stat, (p) => ({ ...p, mode: { ...p.mode, capture: v as CaptureMode, ...(v === 'bucket' && !p.mode.bucket ? { bucket: 'mean' as BucketMode } : {}), every: p.mode.every || { kind: 'total', n: 100 } } }))} />
                </Field>
                {cur.mode.capture === 'bucket' && (
                  <Field label="Bucket mode">
                    <Select ariaLabel="Bucket mode" value={cur.mode.bucket || 'mean'} options={BUCKET} onChange={(v) => patch(cur.stat, (p) => ({ ...p, mode: { ...p.mode, bucket: v as BucketMode } }))} />
                  </Field>
                )}
                {(cur.mode.capture === 'bucket' || cur.mode.capture === 'sample') && (
                  <div className="grid grid-cols-2 gap-2">
                    <Field label="Sample frequency">
                      <Select ariaLabel="Sample frequency" value={cur.mode.every?.kind || 'total'} options={[{ value: 'seconds', label: 'every n seconds' }, { value: 'values', label: 'every n values' }, { value: 'total', label: 'total of n values' }]}
                        onChange={(v) => patch(cur.stat, (p) => ({ ...p, mode: { ...p.mode, every: { kind: v as 'seconds' | 'values' | 'total', n: p.mode.every?.n || 100 } } }))} />
                    </Field>
                    <Field label="n">
                      <Input aria-label="n" type="number" min={1} value={cur.mode.every?.n ?? 100} onChange={(e) => { const n = Math.max(1, Math.floor(Number(e.target.value) || 1)); patch(cur.stat, (p) => ({ ...p, mode: { ...p.mode, every: { kind: p.mode.every?.kind || 'total', n } } })) }} />
                    </Field>
                  </div>
                )}
                {cur.mode.capture === 'bucket' && <Checkbox checked={cur.mode.reset !== false} onChange={(v) => patch(cur.stat, (p) => ({ ...p, mode: { ...p.mode, reset: v } }))} label="Reset bucket after each output" />}
                <p className="text-muted-foreground">Mode in effect: <b>{describeMode(cur.mode)}</b>. Applied by the Results Browser when drawing; the stored run keeps the raw per-sample series (NetLab samples at a fixed step).</p>
                <Button size="xs" variant="outline" onClick={() => { patch(cur.stat, (p) => ({ ...p, mode: curDef.default_mode })); toast('Default mode restored', 'ok') }}>Restore default mode</Button>
              </>
            )}
          </div>
        )}
      </Section>
    </div>
  )
}
