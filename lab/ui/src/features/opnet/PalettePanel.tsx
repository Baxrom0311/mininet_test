import { useState } from 'react'
import { ChevronDown, ChevronRight, Plus } from 'lucide-react'
import { DeviceIcon } from '@/components/DeviceIcon'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Checkbox } from '@/components/ui/checkbox'
import { Section } from '@/components/ui/table'
import { toast } from '@/components/ui/toast'
import { ensureMeta, metaOf } from '@/lib/opnet/model'
import { LINK_MODELS, NODE_MODELS, linkCategories, linkModelById, linkParamsOf, nodeCategories } from '@/lib/opnet/palette'
import type { PaletteNodeModel } from '@/lib/opnet/types'
import { addDevice, mutate, saveDeviceConfig, updateLink, useStore } from '@/lib/store'
import { cn } from '@/lib/utils'
import { Empty, linkLabel } from './shared'

export function PalettePanel() {
  const project = useStore((s) => s.project)
  const meta = metaOf(project)
  const [open, setOpen] = useState<Record<string, boolean>>({ Cisco: true, Generic: true })
  const [picked, setPicked] = useState<string[]>([])
  const [filter, setFilter] = useState<'all' | 'Routers' | 'Switches' | 'End systems' | 'Wireless'>('all')

  const place = async (m: PaletteNodeModel) => {
    const n = Object.keys(project.devices).length
    const name = await addDevice(m.type, 140 + (n % 6) * 120, 140 + Math.floor(n / 6) * 110)
    if (!name) return
    const cfg = { ...(useStore.getState().project.devices[name]?.config || {}), ...(m.config || {}) }
    await saveDeviceConfig(name, cfg)
    toast(`${m.label} added as ${name} (${m.type})`, 'ok')
  }
  const apply = async () => {
    const lm = linkModelById(meta.link_model)
    if (!lm) return
    for (const id of picked) if (project.links[id]) await updateLink(id, linkParamsOf(lm))
    toast(`${lm.label} applied to ${picked.length} link(s)`, 'ok')
  }
  const active = linkModelById(meta.link_model)

  return (
    <div className="grid min-h-0 flex-1 grid-cols-1 gap-3 overflow-auto lg:grid-cols-2">
      <Section title="Object Palette: node models" right={
        <span className="flex gap-1">{(['all', 'Routers', 'Switches', 'End systems', 'Wireless'] as const).map((f) => (
          <button key={f} onClick={() => setFilter(f)} className={cn('rounded px-1.5 py-0.5 text-[11px]', filter === f ? 'bg-background shadow' : 'text-muted-foreground hover:text-foreground')}>{f}</button>
        ))}</span>
      }>
        <div className="p-2 text-xs" data-testid="opnet-palette-nodes">
          <p className="px-1 pb-2 text-muted-foreground">Vendor model names are labels on NetLab's generic Linux/FRR/OVS nodes (config.opnet_model); the device type shown is what actually runs.</p>
          {nodeCategories().map((vendor) => {
            const models = NODE_MODELS.filter((m) => m.vendor === vendor && (filter === 'all' || m.category === filter))
            if (!models.length) return null
            return (
              <div key={vendor}>
                <button className="flex w-full items-center gap-1 rounded px-1 py-1 text-left font-semibold hover:bg-muted/40" onClick={() => setOpen({ ...open, [vendor]: !open[vendor] })}>
                  {open[vendor] ? <ChevronDown className="size-3.5" /> : <ChevronRight className="size-3.5" />} {vendor} <span className="font-normal text-muted-foreground">({models.length})</span>
                </button>
                {open[vendor] && (
                  <div className="ml-4 grid grid-cols-2 gap-1.5 pb-2">
                    {models.map((m) => (
                      <button key={m.id} title={m.note} aria-label={`Add ${m.label}`} onClick={() => void place(m)} className="flex items-center gap-2 rounded-md border bg-background/40 p-1.5 text-left hover:border-primary/60 hover:bg-muted/40">
                        <DeviceIcon type={m.type} size={26} className="shrink-0 text-muted-foreground" />
                        <span className="min-w-0 flex-1"><span className="block truncate font-mono">{m.label}</span><span className="block text-[10px] text-muted-foreground">{m.category} · {m.type}</span></span>
                        <Plus className="size-3 text-muted-foreground" />
                      </button>
                    ))}
                  </div>
                )}
              </div>
            )
          })}
        </div>
      </Section>

      <Section title="Object Palette: link models" right={active ? <Badge variant="default">default for new links: {active.label}</Badge> : <Badge variant="outline">no default link model</Badge>}>
        <div className="p-2 text-xs" data-testid="opnet-palette-links">
          {linkCategories().map((cat) => (
            <div key={cat} className="mb-2">
              <p className="px-1 font-semibold">{cat}</p>
              <div className="grid grid-cols-2 gap-1.5">
                {LINK_MODELS.filter((m) => m.category === cat).map((m) => (
                  <button key={m.id} aria-pressed={meta.link_model === m.id} aria-label={`Link model ${m.label}`} title={m.note || `${m.bw} Mbit/s`} onClick={() => mutate((p) => { const x = ensureMeta(p); x.link_model = x.link_model === m.id ? undefined : m.id })}
                    className={cn('flex items-center justify-between rounded-md border bg-background/40 p-1.5 text-left hover:border-primary/60', meta.link_model === m.id && 'border-primary bg-primary/10')}>
                    <span className="font-mono">{m.label}</span><span className="text-muted-foreground">{m.bw} Mbit/s</span>
                  </button>
                ))}
              </div>
            </div>
          ))}
          <p className="px-1 text-muted-foreground">Click a model to make it the default for newly drawn links (click again to clear). Rates are the standard line rates of the OPNET link models; delay is a NetLab default (1 ms).</p>
          <div className="mt-3 border-t pt-2">
            <p className="mb-1 font-semibold">Apply the default link model to existing links</p>
            <div className="mb-2 grid max-h-40 grid-cols-2 gap-x-3 overflow-auto">
              {Object.entries(project.links).map(([id, l]) => <Checkbox key={id} checked={picked.includes(id)} onChange={(v) => setPicked((c) => (v ? [...c, id] : c.filter((x) => x !== id)))} label={<span className="font-mono">{linkLabel(id, l)}</span>} />)}
              {!Object.keys(project.links).length && <Empty>No links.</Empty>}
            </div>
            <Button size="xs" disabled={!picked.length || !active} onClick={() => void apply()}>Apply to {picked.length} link(s)</Button>
          </div>
        </div>
      </Section>
    </div>
  )
}
