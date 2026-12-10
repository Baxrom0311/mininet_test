import { useMemo, useState } from 'react'
import { Plus, RotateCcw, Trash2, Zap, ZapOff } from 'lucide-react'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Checkbox } from '@/components/ui/checkbox'
import { Field, Input } from '@/components/ui/input'
import { Select } from '@/components/ui/select'
import { DataTable, Section } from '@/components/ui/table'
import { toast } from '@/components/ui/toast'
import { applySchedule, ensureMeta, incidentLinks, isLinkUp, metaOf, nodeFailed, scheduleEvents } from '@/lib/opnet/model'
import type { FailureItem, FailureSchedule } from '@/lib/opnet/types'
import { mutate, openWin, updateLink, useStore } from '@/lib/store'
import { Empty, linkLabel } from './shared'

export function TopologyPanel() {
  const project = useStore((s) => s.project)
  const selection = useStore((s) => s.selection)
  const meta = metaOf(project)
  const [picked, setPicked] = useState<string[]>(() => {
    if (selection?.kind === 'device') return ['node:' + selection.id]
    if (selection?.kind === 'link') return ['link:' + selection.id]
    if (selection?.kind === 'multi') return selection.ids.map((i) => 'node:' + i)
    return []
  })
  const toggle = (k: string, on: boolean) => setPicked((p) => (on ? [...p, k] : p.filter((x) => x !== k)))

  const linkIds = (targets: string[]) => [...new Set(targets.flatMap((t) => (t.startsWith('link:') ? [t.slice(5)] : incidentLinks(project, t.slice(5)))))]
  const set = async (ids: string[], up: boolean) => {
    for (const id of ids) if (project.links[id] && isLinkUp(project, id) !== up) await updateLink(id, null, up)
    toast(`${up ? 'Recovered' : 'Failed'} ${ids.length} link(s)`, 'ok')
  }

  const schedules = Object.values(meta.schedules)
  const [cur, setCur] = useState('')
  const sched: FailureSchedule | undefined = meta.schedules[cur] || schedules[0]
  const scenarios = Object.keys(project.scenarios)
  const [target, setTarget] = useState('')
  const [scn, setScn] = useState('')
  const scenario = scn || scenarios[0] || ''
  const [name, setName] = useState('')

  const writeSched = (fn: (s: FailureSchedule) => void) => {
    if (!sched) return
    mutate((p) => { fn(ensureMeta(p).schedules[sched.name]) })
  }
  const targets = useMemo(() => [
    ...Object.keys(project.devices).map((d) => ({ value: 'node:' + d, label: 'node ' + d })),
    ...Object.entries(project.links).map(([id, l]) => ({ value: 'link:' + id, label: 'link ' + linkLabel(id, l) })),
  ], [project.devices, project.links])

  const preview = sched && scenario ? scheduleEvents(project, sched, project.scenarios[scenario].duration) : []

  return (
    <div className="grid min-h-0 flex-1 grid-cols-1 gap-3 overflow-auto lg:grid-cols-2">
      <Section title="Topology menu: Fail / Recover Objects" >
        <div className="space-y-2 p-3 text-xs" data-testid="opnet-fail">
          <p className="text-muted-foreground">Fail Selected Objects brings every link of a node (or the link itself) down; when the network is running the change is applied live. Node failure = all incident links down (OPNET: condition = disabled).</p>
          <div className="flex flex-wrap gap-2">
            <Button size="xs" disabled={!picked.length} onClick={() => set(linkIds(picked), false)}><ZapOff /> Fail Selected Objects</Button>
            <Button size="xs" variant="outline" disabled={!picked.length} onClick={() => set(linkIds(picked), true)}><Zap /> Recover Selected Objects</Button>
            <Button size="xs" variant="outline" onClick={() => set(Object.keys(project.links), true)}><RotateCcw /> Recover All Objects</Button>
            <Button size="xs" variant="ghost" onClick={() => setPicked([])}>Clear selection</Button>
          </div>
          <div className="grid max-h-80 grid-cols-2 gap-x-4 gap-y-0.5 overflow-auto rounded border p-2">
            <div>
              <p className="mb-1 font-semibold">Nodes</p>
              {Object.keys(project.devices).map((d) => (
                <div key={d} className="flex items-center justify-between gap-1">
                  <Checkbox checked={picked.includes('node:' + d)} onChange={(v) => toggle('node:' + d, v)} label={<span className="font-mono">{d}</span>} />
                  {nodeFailed(project, d) && <Badge variant="destructive">failed</Badge>}
                </div>
              ))}
              {!Object.keys(project.devices).length && <Empty>No nodes.</Empty>}
            </div>
            <div>
              <p className="mb-1 font-semibold">Links</p>
              {Object.entries(project.links).map(([id, l]) => (
                <div key={id} className="flex items-center justify-between gap-1">
                  <Checkbox checked={picked.includes('link:' + id)} onChange={(v) => toggle('link:' + id, v)} label={<span className="font-mono">{linkLabel(id, l)}</span>} />
                  {!isLinkUp(project, id) && <Badge variant="destructive">down</Badge>}
                </div>
              ))}
            </div>
          </div>
        </div>
      </Section>

      <Section title="Failure / Recovery schedule (reusable named object)" right={
        <span className="flex items-center gap-1.5">
          <Input aria-label="New schedule name" className="h-7 w-28 text-xs" placeholder="schedule name" value={name} onChange={(e) => setName(e.target.value)} />
          <Button size="xs" variant="outline" onClick={() => {
            const n = name.trim()
            if (!n || meta.schedules[n]) { toast('Enter a unique name', 'error'); return }
            mutate((p) => { ensureMeta(p).schedules[n] = { name: n, items: [] } })
            setName(''); setCur(n)
          }}><Plus /> New</Button>
        </span>
      }>
        <div className="space-y-2 p-3 text-xs" data-testid="opnet-schedule">
          {!sched ? <Empty>No schedules. Create one, add targets with a failure time and an optional recovery delay, then apply it to any scenario. It expands to ordinary link_down/link_up events that all three engines execute.</Empty> : (
            <>
              <div className="flex flex-wrap items-center gap-2">
                <div className="w-44"><Select ariaLabel="Schedule" value={sched.name} onChange={setCur} options={schedules.map((s) => ({ value: s.name, label: s.name }))} /></div>
                <Button size="xs" variant="ghost" aria-label="Delete schedule" onClick={() => { mutate((p) => { delete ensureMeta(p).schedules[sched.name] }); setCur('') }}><Trash2 /> Delete</Button>
              </div>
              <DataTable empty="No items yet." columns={['Target', 'Fail at (s)', 'Recover after (s, blank = never)', '']}
                rows={sched.items.map((it, i) => [
                  <span key="t" className="font-mono">{it.target}</span>,
                  <Input key="f" aria-label={`Fail at ${it.target}`} type="number" min={0} className="h-6 w-20 text-xs" value={it.fail_at} onChange={(e) => writeSched((s) => { s.items[i].fail_at = Math.max(0, Number(e.target.value) || 0) })} />,
                  <Input key="r" aria-label={`Recover after ${it.target}`} type="number" min={0} className="h-6 w-24 text-xs" value={it.recover_after ?? ''} onChange={(e) => writeSched((s) => { s.items[i].recover_after = e.target.value === '' ? null : Math.max(0, Number(e.target.value)) })} />,
                  <Button key="x" size="icon" variant="ghost" className="size-6" aria-label="Remove item" onClick={() => writeSched((s) => { s.items.splice(i, 1) })}><Trash2 className="size-3.5" /></Button>,
                ])} />
              <div className="flex items-end gap-2">
                <Field label="Add target" className="flex-1"><Select ariaLabel="Add target" value={target} onChange={setTarget} placeholder="node or link" options={targets} /></Field>
                <Button size="xs" disabled={!target} onClick={() => { const it: FailureItem = { target, fail_at: 5, recover_after: 5 }; writeSched((s) => { s.items.push(it) }); setTarget('') }}><Plus /> Add</Button>
              </div>
              <div className="flex flex-wrap items-end gap-2 border-t pt-2">
                <Field label="Apply to scenario" className="w-48"><Select ariaLabel="Apply to scenario" value={scenario} onChange={setScn} options={scenarios.map((s) => ({ value: s, label: s }))} /></Field>
                <Button size="xs" disabled={!scenario || !sched.items.length} onClick={() => { let n = 0; mutate((p) => { n = applySchedule(p, scenario, ensureMeta(p).schedules[sched.name]) }); toast(`${n} event(s) added to ${scenario}`, 'ok') }}>Apply</Button>
                {scenario && <Button size="xs" variant="outline" onClick={() => openWin('scenario', scenario, { tab: 'events' })}>Open scenario editor</Button>}
              </div>
              {!!preview.length && <p className="text-muted-foreground" data-testid="opnet-schedule-preview">Preview ({preview.length}): {preview.slice(0, 8).map((e) => `${e.t}s ${e.action.replace('link_', '')} ${e.link}`).join(', ')}{preview.length > 8 ? ' …' : ''}</p>}
              <p className="text-muted-foreground">Random failures (MTBF / MTTR) are configured in the scenario editor under Failures.</p>
            </>
          )}
        </div>
      </Section>
    </div>
  )
}
