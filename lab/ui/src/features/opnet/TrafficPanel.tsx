import { useState } from 'react'
import { Plus, Trash2 } from 'lucide-react'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Checkbox } from '@/components/ui/checkbox'
import { Field, Input } from '@/components/ui/input'
import { Select } from '@/components/ui/select'
import { DataTable, Section } from '@/components/ui/table'
import { Segmented } from '@/components/ui/tabs'
import { toast } from '@/components/ui/toast'
import { ensureMeta, metaOf } from '@/lib/opnet/model'
import { APP_PRESETS, DEFAULT_PROFILE, DEFAULT_TASK, customToDefinition, deployProfile, expandDeployment, seedPresets } from '@/lib/opnet/traffic'
import type { AppDefinition, OperationMode, TaskPhase } from '@/lib/opnet/types'
import { mutate, useStore } from '@/lib/store'
import { Empty } from './shared'

type Sub = 'apps' | 'profiles' | 'tasks' | 'deploy'
const KINDS: AppDefinition['kind'][] = ['http', 'ftp', 'voip', 'video', 'tcp', 'udp']
const MODES: { value: OperationMode; label: string }[] = [{ value: 'simultaneous', label: 'Simultaneous' }, { value: 'serial_ordered', label: 'Serial (Ordered)' }, { value: 'serial_random', label: 'Serial (Random, seeded)' }]

export function TrafficPanel() {
  const [sub, setSub] = useState<Sub>('apps')
  return (
    <div className="flex min-h-0 flex-1 flex-col gap-3 overflow-auto">
      <div className="flex flex-wrap items-center gap-2">
        <Segmented<Sub> value={sub} onChange={setSub} items={[{ value: 'apps', label: 'Application Config' }, { value: 'profiles', label: 'Profile Config' }, { value: 'tasks', label: 'Task Config' }, { value: 'deploy', label: 'Deployment' }]} />
        <span className="text-xs text-muted-foreground">Standard workflow: configure applications, define profiles, deploy to clients/servers, run. Definitions are NetLab mappings onto scenario apps, not OPNET's stochastic models.</span>
      </div>
      {sub === 'apps' && <Apps />}
      {sub === 'profiles' && <Profiles />}
      {sub === 'tasks' && <Tasks />}
      {sub === 'deploy' && <Deploy />}
    </div>
  )
}

function Apps() {
  const project = useStore((s) => s.project)
  const apps = Object.values(metaOf(project).applications)
  const tasks = Object.values(metaOf(project).tasks)
  const [name, setName] = useState('')
  const [customTasks, setCustomTasks] = useState<string[]>([])
  const upd = (n: string, fn: (a: AppDefinition) => void) => mutate((p) => { fn(ensureMeta(p).applications[n]) })
  const P = (n: string, key: keyof AppDefinition['params'], num = false) => (
    <Input aria-label={`${n} ${String(key)}`} className="h-6 w-24 text-xs" defaultValue={(project.opnet as any)?.applications?.[n]?.params?.[key] ?? ''}
      onBlur={(e) => { const raw = e.target.value.trim(); upd(n, (a) => { if (raw === '') delete (a.params as any)[key]; else (a.params as any)[key] = num ? Number(raw) : raw }) }} />
  )
  return (
    <Section title="Application Definitions" right={
      <span className="flex items-center gap-1.5">
        <Button size="xs" variant="outline" onClick={() => { mutate((p) => seedPresets(p)); toast('Preset rows added', 'ok') }}>Add OPNET presets ({APP_PRESETS.length})</Button>
      </span>
    }>
      <div data-testid="opnet-apps">
        <DataTable empty="No applications. Add the OPNET preset rows or create a custom application."
          columns={['Name', 'Kind', 'Parameters (NetLab mapping)', 'Note', '']}
          rows={apps.map((a) => [
            <span key="n" className="font-mono">{a.name}</span>,
            <Badge key="k" variant="outline">{a.kind}</Badge>,
            <span key="p" className="flex flex-wrap items-center gap-1 text-[11px]">
              {a.kind === 'http' && <>page {P(a.name, 'page')} think(s) {P(a.name, 'think', true)}</>}
              {a.kind === 'ftp' && <>file {P(a.name, 'file')}</>}
              {a.kind === 'voip' && <>codec {P(a.name, 'codec')} dscp {P(a.name, 'dscp', true)}</>}
              {a.kind === 'video' && <>preset {P(a.name, 'preset')}</>}
              {(a.kind === 'tcp' || a.kind === 'custom') && <>bytes {P(a.name, 'bytes', true)} rate {P(a.name, 'rate')}</>}
              {a.kind === 'udp' && <>rate {P(a.name, 'rate')} size {P(a.name, 'size', true)}</>}
              {a.kind === 'custom' && <span className="text-muted-foreground">tasks: {(a.tasks || []).join(', ') || '—'}</span>}
            </span>,
            <span key="o" className="text-muted-foreground">{a.note || ''}</span>,
            <Button key="d" size="icon" variant="ghost" className="size-6" aria-label={`Delete ${a.name}`} onClick={() => mutate((p) => { delete ensureMeta(p).applications[a.name] })}><Trash2 className="size-3.5" /></Button>,
          ])} />
        <div className="flex flex-wrap items-end gap-2 border-t p-2.5 text-xs">
          <Field label="New application" className="w-52"><Input aria-label="New application name" value={name} onChange={(e) => setName(e.target.value)} placeholder="My Application" /></Field>
          <Field label="Kind" className="w-32"><Select ariaLabel="New application kind" value="" placeholder="create as…" onChange={(k) => { if (!name.trim() || metaOf(project).applications[name.trim()]) { toast('Enter a unique name', 'error'); return } mutate((p) => { ensureMeta(p).applications[name.trim()] = { name: name.trim(), kind: k as AppDefinition['kind'], params: k === 'http' ? { page: '100KB', think: 10 } : k === 'tcp' ? { bytes: 1_000_000 } : k === 'udp' ? { rate: '1Mbps' } : k === 'voip' ? { codec: 'g711' } : k === 'video' ? { preset: '720p' } : { file: '1MB', direction: 'download' } } }); setName('') }} options={KINDS.map((k) => ({ value: k, label: `create as ${k}` }))} /></Field>
          <Field label="Custom (from tasks)" className="min-w-48">
            <div className="flex flex-wrap items-center gap-2">
              {tasks.map((t) => <Checkbox key={t.name} checked={customTasks.includes(t.name)} onChange={(v) => setCustomTasks((c) => (v ? [...c, t.name] : c.filter((x) => x !== t.name)))} label={t.name} />)}
              {!tasks.length && <span className="text-muted-foreground">define tasks first</span>}
              <Button size="xs" variant="outline" disabled={!customTasks.length || !name.trim()} onClick={() => { const n = name.trim(); mutate((p) => { const m = ensureMeta(p); m.applications[n] = customToDefinition(n, customTasks.map((t) => m.tasks[t])) }); setName(''); setCustomTasks([]) }}>Create custom</Button>
            </div>
          </Field>
        </div>
      </div>
    </Section>
  )
}

function Profiles() {
  const project = useStore((s) => s.project)
  const meta = metaOf(project)
  const profiles = Object.values(meta.profiles)
  const apps = Object.keys(meta.applications)
  const [name, setName] = useState('')
  const [cur, setCur] = useState('')
  const prof = meta.profiles[cur] || profiles[0]
  const upd = (fn: (p: NonNullable<typeof prof>) => void) => prof && mutate((p) => { fn(ensureMeta(p).profiles[prof.name]) })
  const numField = (label: string, key: 'start' | 'repetitions' | 'inter_repetition', min = 0) => (
    <Field label={label} className="w-32"><Input aria-label={label} type="number" min={min} value={prof![key]} onChange={(e) => upd((p) => { p[key] = Math.max(min, Number(e.target.value) || 0) })} /></Field>
  )
  return (
    <Section title="Profile Configuration" right={
      <span className="flex items-center gap-1.5">
        <Input aria-label="New profile name" className="h-7 w-28 text-xs" placeholder="engineer" value={name} onChange={(e) => setName(e.target.value)} />
        <Button size="xs" variant="outline" onClick={() => { const n = name.trim(); if (!n || meta.profiles[n]) { toast('Enter a unique name', 'error'); return } mutate((p) => { ensureMeta(p).profiles[n] = DEFAULT_PROFILE(n) }); setName(''); setCur(n) }}><Plus /> New</Button>
      </span>
    }>
      <div className="space-y-2 p-3 text-xs" data-testid="opnet-profiles">
        {!prof ? <Empty>No profiles. A profile lists applications with start offset and duration, plus profile start, repetition and operation mode.</Empty> : (
          <>
            <div className="flex flex-wrap items-end gap-2">
              <Field label="Profile" className="w-44"><Select ariaLabel="Profile" value={prof.name} onChange={setCur} options={profiles.map((p) => ({ value: p.name, label: p.name }))} /></Field>
              {numField('Start time (s)', 'start')}
              <Field label="Duration (s, blank = end of scenario)" className="w-40"><Input aria-label="Profile duration" type="number" min={0} value={prof.duration ?? ''} onChange={(e) => upd((p) => { p.duration = e.target.value === '' ? null : Math.max(0, Number(e.target.value)) })} /></Field>
              {numField('Repetitions', 'repetitions', 1)}
              {numField('Inter-repetition (s)', 'inter_repetition')}
              <Field label="Operation mode" className="w-48"><Select ariaLabel="Operation mode" value={prof.mode} onChange={(v) => upd((p) => { p.mode = v as OperationMode })} options={MODES} /></Field>
              <Button size="xs" variant="ghost" onClick={() => { mutate((p) => { delete ensureMeta(p).profiles[prof.name]; delete ensureMeta(p).deployments[prof.name] }); setCur('') }}><Trash2 /> Delete</Button>
            </div>
            <DataTable empty="No applications in the profile." columns={['Application', 'Start offset (s)', 'Duration (s, blank = end of profile)', '']}
              rows={prof.apps.map((a, i) => [
                <span key="a" className="font-mono">{a.app}</span>,
                <Input key="o" aria-label={`Offset ${a.app}`} type="number" min={0} className="h-6 w-20 text-xs" value={a.start_offset} onChange={(e) => upd((p) => { p.apps[i].start_offset = Math.max(0, Number(e.target.value) || 0) })} />,
                <Input key="d" aria-label={`Duration ${a.app}`} type="number" min={0} className="h-6 w-24 text-xs" value={a.duration ?? ''} onChange={(e) => upd((p) => { p.apps[i].duration = e.target.value === '' ? null : Math.max(0.001, Number(e.target.value)) })} />,
                <Button key="x" size="icon" variant="ghost" className="size-6" aria-label="Remove" onClick={() => upd((p) => { p.apps.splice(i, 1) })}><Trash2 className="size-3.5" /></Button>,
              ])} />
            <Field label="Add application" className="w-72"><Select ariaLabel="Add application to profile" value="" placeholder={apps.length ? 'choose application' : 'define applications first'} onChange={(v) => v && upd((p) => { p.apps.push({ app: v, start_offset: 0, duration: null }) })} options={apps.map((a) => ({ value: a, label: a }))} /></Field>
          </>
        )}
      </div>
    </Section>
  )
}

function Tasks() {
  const project = useStore((s) => s.project)
  const tasks = Object.values(metaOf(project).tasks)
  const [name, setName] = useState('')
  const upd = (t: string, fn: (x: { phases: TaskPhase[] }) => void) => mutate((p) => { fn(ensureMeta(p).tasks[t]) })
  return (
    <Section title="Task Configuration (custom application tasks and phases)" right={
      <span className="flex items-center gap-1.5">
        <Input aria-label="New task name" className="h-7 w-28 text-xs" placeholder="task name" value={name} onChange={(e) => setName(e.target.value)} />
        <Button size="xs" variant="outline" onClick={() => { const n = name.trim(); if (!n || metaOf(project).tasks[n]) { toast('Enter a unique name', 'error'); return } mutate((p) => { ensureMeta(p).tasks[n] = DEFAULT_TASK(n) }); setName('') }}><Plus /> New</Button>
      </span>
    }>
      <div className="space-y-3 p-3 text-xs" data-testid="opnet-tasks">
        {!tasks.length && <Empty>No tasks. A task is a sequence of phases (request/response, send, think). Compose tasks into a custom application in Application Config.</Empty>}
        {tasks.map((t) => (
          <div key={t.name} className="rounded border p-2">
            <div className="mb-1 flex items-center justify-between"><b className="font-mono">{t.name}</b>
              <span className="flex gap-1"><Button size="xs" variant="outline" onClick={() => upd(t.name, (x) => x.phases.push({ name: `phase${x.phases.length + 1}`, kind: 'send', bytes: 10_000, think_s: 0 }))}><Plus /> Phase</Button>
                <Button size="xs" variant="ghost" aria-label={`Delete task ${t.name}`} onClick={() => mutate((p) => { delete ensureMeta(p).tasks[t.name] })}><Trash2 /></Button></span></div>
            <DataTable empty="No phases." columns={['Phase', 'Type', 'Bytes', 'Think time (s)', '']}
              rows={t.phases.map((ph, i) => [
                <Input key="n" aria-label={`Phase name ${t.name} ${i}`} className="h-6 w-28 text-xs" value={ph.name} onChange={(e) => upd(t.name, (x) => { x.phases[i].name = e.target.value })} />,
                <Select key="k" ariaLabel={`Phase type ${t.name} ${i}`} value={ph.kind} onChange={(v) => upd(t.name, (x) => { x.phases[i].kind = v as TaskPhase['kind'] })} options={['request_response', 'send', 'think'].map((k) => ({ value: k, label: k }))} className="h-6" />,
                <Input key="b" aria-label={`Bytes ${t.name} ${i}`} type="number" min={0} className="h-6 w-24 text-xs" value={ph.bytes} onChange={(e) => upd(t.name, (x) => { x.phases[i].bytes = Math.max(0, Number(e.target.value) || 0) })} />,
                <Input key="t" aria-label={`Think ${t.name} ${i}`} type="number" min={0} className="h-6 w-20 text-xs" value={ph.think_s} onChange={(e) => upd(t.name, (x) => { x.phases[i].think_s = Math.max(0, Number(e.target.value) || 0) })} />,
                <Button key="x" size="icon" variant="ghost" className="size-6" aria-label="Remove phase" onClick={() => upd(t.name, (x) => { x.phases.splice(i, 1) })}><Trash2 className="size-3.5" /></Button>,
              ])} />
          </div>
        ))}
      </div>
    </Section>
  )
}

function Deploy() {
  const project = useStore((s) => s.project)
  const meta = metaOf(project)
  const profiles = Object.keys(meta.profiles)
  const [prof, setProf] = useState('')
  const pname = prof || profiles[0] || ''
  const scenarios = Object.keys(project.scenarios)
  const [scn, setScn] = useState('')
  const scenario = scn || scenarios[0] || ''
  const devs = Object.entries(project.devices).filter(([, d]) => ['host', 'laptop', 'workstation', 'tablet', 'server', 'iot', 'ipphone', 'smartphone'].includes(d.type)).map(([n]) => n)
  const dep = meta.deployments[pname] || { profile: pname, clients: [], servers: [] }
  const set = (fn: (d: typeof dep) => void) => mutate((p) => { const m = ensureMeta(p); const d = m.deployments[pname] || (m.deployments[pname] = { profile: pname, clients: [], servers: [] }); fn(d) })
  const preview = pname && scenario && meta.profiles[pname] ? expandDeployment(project, meta.applications, meta.profiles[pname], dep, project.scenarios[scenario].duration) : []
  if (!profiles.length) return <Section title="Deployment"><Empty>Define a profile first.</Empty></Section>
  const list = (key: 'clients' | 'servers', title: string, hint: string) => (
    <div><p className="mb-1 font-semibold">{title} <span className="font-normal text-muted-foreground">{hint}</span></p>
      {devs.map((d) => <div key={d}><Checkbox checked={dep[key].includes(d)} onChange={(v) => set((x) => { x[key] = v ? [...x[key], d] : x[key].filter((n) => n !== d) })} label={<span className="font-mono">{d}</span>} /></div>)}</div>
  )
  return (
    <Section title="Application Deployment">
      <div className="space-y-3 p-3 text-xs" data-testid="opnet-deploy">
        <div className="flex flex-wrap items-end gap-2">
          <Field label="Profile" className="w-44"><Select ariaLabel="Deploy profile" value={pname} onChange={setProf} options={profiles.map((p) => ({ value: p, label: p }))} /></Field>
          <Field label="Target scenario" className="w-44"><Select ariaLabel="Deploy scenario" value={scenario} onChange={setScn} options={scenarios.map((p) => ({ value: p, label: p }))} /></Field>
          <Button size="xs" disabled={!preview.length || !scenario} onClick={() => { let n = 0; mutate((p) => { n = deployProfile(p, scenario, pname) }); toast(`${n} application(s) deployed to ${scenario}`, 'ok') }}>Deploy ({preview.length} apps)</Button>
        </div>
        <div className="grid grid-cols-2 gap-4">
          {list('clients', 'Clients', '(Supported Profiles)')}
          {list('servers', 'Servers', '(Supported Services, round-robin Destination Preferences)')}
        </div>
        <p className="text-muted-foreground">Deploying replaces apps previously generated from this profile (ids start with the profile name) and leaves hand-made apps untouched. Result: ordinary scenario apps (see the scenario editor).</p>
      </div>
    </Section>
  )
}
