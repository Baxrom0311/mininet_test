import { useMemo, useState } from 'react'
import { Eye, EyeOff, Star } from 'lucide-react'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Checkbox } from '@/components/ui/checkbox'
import { Input } from '@/components/ui/input'
import { Select } from '@/components/ui/select'
import { Section } from '@/components/ui/table'
import { Segmented } from '@/components/ui/tabs'
import { toast } from '@/components/ui/toast'
import { type AttrDef, attrsFor, defaultOf, effective, getPath, isFlag, parseInput, setDefault, setFlag, setPath, similarDevices } from '@/lib/opnet/attributes'
import type { AttrKind } from '@/lib/opnet/types'
import { mutate, saveDeviceConfig, updateLink, useStore } from '@/lib/store'
import { cn } from '@/lib/utils'
import { Empty, linkLabel } from './shared'

const TIME_RE = /^\d+(\.\d+)?(us|ms|s)?$/

export function AttributesPanel() {
  const project = useStore((s) => s.project)
  const selection = useStore((s) => s.selection)
  const [kind, setKind] = useState<AttrKind>(selection?.kind === 'link' ? 'link' : 'device')
  const [ids, setIds] = useState<string[]>(() => (selection?.kind === 'device' ? [selection.id] : selection?.kind === 'link' ? [selection.id] : selection?.kind === 'multi' ? selection.ids : []))
  const [showHidden, setShowHidden] = useState(false)
  const [filter, setFilter] = useState('')

  const objects = kind === 'device' ? Object.keys(project.devices) : Object.keys(project.links)
  const valid = ids.filter((i) => objects.includes(i))
  const first = valid[0]
  const types = new Set(valid.map((i) => (kind === 'device' ? project.devices[i].type : 'link')))
  // attributes applicable to every selected object
  const defs = useMemo(() => {
    if (!first) return []
    const all = kind === 'link' ? attrsFor('link') : attrsFor('device', project.devices[first].type)
    return all.filter((d) => valid.every((i) => kind === 'link' || !d.types || d.types.includes(project.devices[i].type)))
  }, [project, first, kind, valid.join('|')])

  const visible = defs.filter((d) => showHidden || !isFlag(project, d, 'hidden'))
  const promoted = visible.filter((d) => isFlag(project, d, 'promoted'))
  const rest = visible.filter((d) => !isFlag(project, d, 'promoted'))

  /** persist through the store functions so a running network is updated live */
  const commit = async (def: AttrDef, value: unknown) => {
    if (kind === 'link') {
      for (const id of valid) {
        if (def.path === 'up') await updateLink(id, null, value as boolean)
        else await updateLink(id, { [def.path.replace('params.', '')]: value } as any)
      }
    } else {
      for (const id of valid) {
        const cfg = JSON.parse(JSON.stringify(project.devices[id].config || {}))
        setPath({ config: cfg }, def.path, value)
        await saveDeviceConfig(id, cfg)
      }
    }
  }
  const edit = (def: AttrDef, raw: string) => {
    const v = parseInput(def, raw)
    if (v === undefined) { toast(`Invalid value for ${def.label}`, 'error'); return }
    if ((def.key === 'delay' || def.key === 'jitter') && !TIME_RE.test(String(v))) { toast('Use a time like 5ms, 200us or 1s', 'error'); return }
    void commit(def, v)
  }
  const valueOf = (def: AttrDef) => {
    const vals = valid.map((i) => effective(project, def, i))
    const same = vals.every((v) => JSON.stringify(v.value) === JSON.stringify(vals[0].value))
    return { value: same ? vals[0].value : undefined, source: vals[0].source, mixed: !same, sources: [...new Set(vals.map((v) => v.source))] }
  }

  const row = (def: AttrDef) => {
    const v = valueOf(def)
    const str = v.mixed ? '' : String(v.value ?? '')
    const dflt = defaultOf(project, def)
    return (
      <tr key={def.key} className="border-b border-border/50" data-attr={def.key}>
        <td className="px-1.5 py-1">
          <button aria-label={`${isFlag(project, def, 'promoted') ? 'Unpromote' : 'Promote'} ${def.label}`} aria-pressed={isFlag(project, def, 'promoted')} title="Promote: pin this attribute to the top of the editor"
            onClick={() => mutate((p) => setFlag(p, def, 'promoted', !isFlag(p, def, 'promoted')))}>
            <Star className={cn('size-3.5', isFlag(project, def, 'promoted') ? 'fill-amber-400 text-amber-400' : 'text-muted-foreground')} />
          </button>
        </td>
        <td className="px-1.5 py-1">
          <button aria-label={`${isFlag(project, def, 'hidden') ? 'Unhide' : 'Hide'} ${def.label}`} title="Hide this attribute" onClick={() => mutate((p) => setFlag(p, def, 'hidden', !isFlag(p, def, 'hidden')))}>
            {isFlag(project, def, 'hidden') ? <EyeOff className="size-3.5 text-muted-foreground" /> : <Eye className="size-3.5 text-muted-foreground" />}
          </button>
        </td>
        <td className="px-1.5 py-1 font-medium">{def.label}{def.unit && <span className="text-muted-foreground"> ({def.unit})</span>}</td>
        <td className="w-44 px-1.5 py-1">
          {def.type === 'bool' ? (
            <Checkbox checked={v.value === true} onChange={(x) => void commit(def, x)} label={v.mixed ? 'mixed' : v.value ? 'yes' : 'no'} />
          ) : def.type === 'enum' ? (
            <Select ariaLabel={def.label} value={v.mixed ? '' : str} onChange={(x) => edit(def, x)} placeholder="mixed" options={def.options!.map((o) => ({ value: o, label: o }))} />
          ) : (
            <Input key={`${valid.join(',')}-${str}`} aria-label={def.label} type={def.type === 'number' ? 'number' : 'text'} className="h-7 text-xs" placeholder={v.mixed ? 'mixed' : ''} defaultValue={str}
              onBlur={(e) => { if (e.target.value !== str && (e.target.value !== '' || def.type === 'string')) edit(def, e.target.value) }}
              onKeyDown={(e) => { if (e.key === 'Enter') (e.target as HTMLInputElement).blur() }} />
          )}
        </td>
        <td className="px-1.5 py-1">{v.sources.map((s) => <Badge key={s} variant={s === 'explicit' ? 'default' : 'outline'}>{s}</Badge>)}</td>
        <td className="whitespace-nowrap px-1.5 py-1">
          <Button size="xs" variant="ghost" title={`Make the current value the default for all ${kind === 'link' ? 'links' : 'nodes'}`} disabled={v.mixed} onClick={() => { mutate((p) => setDefault(p, def, v.value)); toast(`Default ${def.label} = ${String(v.value)}`, 'ok') }}>Set default</Button>
          <Button size="xs" variant="ghost" title={`Reset to default (${String(dflt)})`} onClick={() => void commit(def, dflt)}>Reset</Button>
        </td>
      </tr>
    )
  }

  const list = objects.filter((o) => o.toLowerCase().includes(filter.toLowerCase()))
  return (
    <div className="grid min-h-0 flex-1 grid-cols-[230px_1fr] gap-3 overflow-hidden">
      <Section title="Objects" className="flex min-h-0 flex-col overflow-hidden" right={
        <Segmented<AttrKind> value={kind} onChange={(k) => { setKind(k); setIds([]) }} items={[{ value: 'device', label: 'Nodes' }, { value: 'link', label: 'Links' }]} className="h-7" />
      }>
        <div className="space-y-1.5 p-2 text-xs">
          <Input aria-label="Find" className="h-7 text-xs" placeholder="-- Find --" value={filter} onChange={(e) => setFilter(e.target.value)} />
          <div className="flex flex-wrap gap-1">
            <Button size="xs" variant="outline" onClick={() => setIds(list)}>All</Button>
            {kind === 'device' && <Button size="xs" variant="outline" disabled={!first} title="Select Similar Nodes (same type)" onClick={() => first && setIds(similarDevices(project, first))}>Similar</Button>}
            <Button size="xs" variant="ghost" onClick={() => setIds([])}>None</Button>
          </div>
        </div>
        <div className="min-h-0 flex-1 overflow-auto p-2 pt-0 text-xs" data-testid="opnet-attr-objects">
          {list.map((o) => (
            <div key={o}><Checkbox checked={ids.includes(o)} onChange={(v) => setIds((cur) => (v ? [...cur, o] : cur.filter((x) => x !== o)))} label={<span className="font-mono">{kind === 'link' ? linkLabel(o, project.links[o]) : `${o} (${project.devices[o].type})`}</span>} /></div>
          ))}
          {!list.length && <Empty>No objects.</Empty>}
        </div>
      </Section>

      <Section title={valid.length > 1 ? `Edit Attributes: ${valid.length} selected objects` : first ? `Edit Attributes: ${first}` : 'Edit Attributes'} className="overflow-auto" right={
        <Checkbox checked={showHidden} onChange={setShowHidden} label="show hidden" />
      }>
        {!first ? <Empty>Select one or more objects. Edits apply to the whole selection; mixed values are shown blank.</Empty> : types.size > 1 ? <Empty>Selected nodes have different types; showing attributes common to all.</Empty> : null}
        {!!first && (
          <div className="p-2 text-xs" data-testid="opnet-attr-table">
            <table className="w-full">
              <thead><tr className="border-b text-left text-[11px] text-muted-foreground"><th className="w-6" title="promote">★</th><th className="w-6" title="hide" /><th>Attribute</th><th>Value</th><th>Source</th><th /></tr></thead>
              <tbody>
                {!!promoted.length && <tr><td colSpan={6} className="pt-2 text-[11px] font-semibold uppercase tracking-wide text-amber-500">Promoted</td></tr>}
                {promoted.map(row)}
                {!!promoted.length && <tr><td colSpan={6} className="pt-3 text-[11px] font-semibold uppercase tracking-wide text-muted-foreground">Other attributes</td></tr>}
                {rest.map(row)}
              </tbody>
            </table>
            <p className="mt-3 text-muted-foreground">
              Source: <b>explicit</b> = stored on the object; <b>default</b> = inherited from the per-{kind === 'link' ? 'link' : 'node'} default (Set default); <b>built-in</b> = model default.
              New {kind === 'link' ? 'links' : 'nodes'} take the defaults set here. Promote pins an attribute on top; hide removes it from this editor (the value is kept).
            </p>
            {kind === 'device' && getPath(project.devices[first], 'config.opnet_model') ? <p className="mt-1 text-muted-foreground">Derived model: <b>{String(getPath(project.devices[first], 'config.opnet_model'))}</b></p> : null}
          </div>
        )}
      </Section>
    </div>
  )
}
