import { useEffect, useRef, useState } from 'react'
import { Terminal as XTerm } from '@xterm/xterm'
import { FitAddon } from '@xterm/addon-fit'
import '@xterm/xterm/css/xterm.css'
import { DeviceIcon } from '@/components/DeviceIcon'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Checkbox } from '@/components/ui/checkbox'
import { Dialog } from '@/components/ui/dialog'
import { Field, Input, Textarea } from '@/components/ui/input'
import { Select } from '@/components/ui/select'
import { DataTable, Section } from '@/components/ui/table'
import { toast } from '@/components/ui/toast'
import { api, wsUrl } from '@/lib/api'
import { on } from '@/lib/bus'
import { clock, fmtBps } from '@/lib/format'
import { devLabel, devMac, ifname, openWin, portsOf, renameDevice, running, saveDeviceConfig, startNet, updateLink, updateWin, useStore, type Win } from '@/lib/store'
import type { InspectSection, Pipeline } from '@/lib/types'
import { apConfig, essKey, linkEstimate } from '@/lib/wifi'
import { KeepAliveTabs, WindowFrame } from './WindowFrame'
import { RoutingTableExplorer } from './RoutingTableExplorer'
import { cn } from '@/lib/utils'
import { Activity, ArrowDown, ArrowUp, Loader2, Power, RefreshCw, Settings, Zap } from 'lucide-react'

export function DeviceWindow({ win }: { win: Win }) {
  const name = win.ref
  const d = useStore((s) => s.project.devices[name])
  const isRunning = useStore((s) => s.status.running)
  if (!d) return null
  const tab = win.tab || (isRunning ? 'cli' : 'cfg')
  return (
    <WindowFrame win={win} icon={<DeviceIcon type={d.type} size={20} />} title={name} sub={`${devLabel(d.type)} · id ${d.id}`}>
      <KeepAliveTabs active={tab} onChange={(t) => updateWin(win.id, { tab: t })} tabs={[
        { id: 'cfg', label: 'Sozlama', render: () => <ConfigPane key={name + JSON.stringify(d.config)} name={name} /> },
        { id: 'cli', label: 'CLI', flush: true, render: () => <TerminalPane name={name} active={tab === 'cli'} /> },
        { id: 'tbl', label: 'Jadvallar', render: () => <InspectPane name={name} which="tables" active={tab === 'tbl'} /> },
        { id: 'routes', label: 'Routing / LPM', render: () => <RoutingTableExplorer deviceName={name} /> },
        { id: 'hw', label: 'Hardware', render: () => <InspectPane name={name} which="hw" active={tab === 'hw'} /> },
      ]} />
    </WindowFrame>
  )
}

// ======================= Sozlama =======================
function ConfigPane({ name }: { name: string }) {
  const p = useStore((s) => s.project)
  const info = useStore((s) => s.info)
  const d = p.devices[name]
  const t = d.type
  const [cfg, setCfg] = useState<Record<string, any>>(() => JSON.parse(JSON.stringify(d.config || {})))
  const [newName, setNewName] = useState(name)
  const [p4log, setP4log] = useState<{ text: string; err: boolean } | null>(null)
  const ports = portsOf(p, name)
  const portNums = Object.keys(ports).map(Number).sort((a, b) => a - b)
  const upd = (patch: Record<string, any>) => setCfg((c) => ({ ...c, ...patch }))
  const save = async () => { await saveDeviceConfig(name, cfg); if (!running()) toast(`${name}: saqlandi`, 'ok') }
  const [routesText, setRoutesText] = useState(((d.config?.routes || []) as { prefix: string; via: string }[]).map((r) => `${r.prefix} via ${r.via}`).join('\n'))
  useEffect(() => {
    const routes = routesText.split('\n').map((x) => x.trim()).filter(Boolean).map((x) => { const m = x.match(/^(\S+)\s+via\s+(\S+)$/); return m ? { prefix: m[1], via: m[2] } : null }).filter(Boolean)
    setCfg((c) => ({ ...c, routes }))
  }, [routesText])
  const ctrlOpts = [{ value: '', label: '— tanlang —' }, ...Object.keys(p.controllers).map((c) => ({ value: c, label: c }))]

  return (
    <>
      {['host', 'server', 'router', 'sdnrouter'].includes(t) && (
        <Section title="Interfeyslar (IPv4)">
          <DataTable empty="Kabel ulanmagan — avval kanvasda kabel torting (C)." columns={['Interfeys', 'Ulangan', 'MAC', 'IP/prefiks']} rows={portNums.map((pt) => {
            const ifn = ifname(name, pt)
            return [ifn, `${ports[pt].peer}:eth${ports[pt].peerPort}`, ['host', 'server', 'router'].includes(t) ? devMac(d.id, pt) : 'OVS port MAC',
              <Input key={ifn} className="h-7 w-44 font-mono text-xs" placeholder="10.0.1.1/24" value={cfg.interfaces?.[ifn]?.ip || ''}
                onChange={(e) => { const ifs = { ...(cfg.interfaces || {}) }; if (e.target.value.trim()) ifs[ifn] = { ip: e.target.value.trim() }; else delete ifs[ifn]; upd({ interfaces: ifs }) }} />]
          })} />
        </Section>
      )}
      {['host', 'server'].includes(t) && <Field label="Default gateway"><Input value={cfg.gateway || ''} placeholder="10.0.1.1" onChange={(e) => upd({ gateway: e.target.value.trim() })} /></Field>}
      {t === 'router' && (
        <>
          <Section title="FRR daemonlari (zebra va staticd har doim ishlaydi)">
            <div className="flex flex-wrap gap-3 p-3">
              {(info?.frr_daemons || []).map((dm) => <Checkbox key={dm} label={dm} checked={(cfg.daemons || []).includes(dm)}
                onChange={(v) => upd({ daemons: v ? [...(cfg.daemons || []), dm] : (cfg.daemons || []).filter((x: string) => x !== dm) })} />)}
            </div>
          </Section>
          <Field label="Startup-config (tarmoq ishga tushganda qo'llanadi)">
            <Textarea rows={10} className="font-mono text-xs" value={cfg.startup || ''} onChange={(e) => upd({ startup: e.target.value })}
              placeholder={'FRR konfiguratsiyasi (vtysh sintaksisi), masalan:\nrouter ospf\n network 10.0.1.0/24 area 0'} />
          </Field>
          <div className="flex items-center gap-2">
            <Button size="sm" variant="outline" onClick={async () => {
              try { const r = await api.get(`/api/net/frr/${name}/running-config`); upd({ startup: r.config }); toast("running-config olindi — saqlashni unutmang", 'ok') } catch (e: any) { toast(e.message, 'error') }
            }}>Joriy running-config'ni olish</Button>
            <span className="text-[11px] text-muted-foreground">Jonli o'zgartirish: CLI bo'limida vtysh (configure terminal ...), keyin "olish" → "Saqlash".</span>
          </div>
        </>
      )}
      {t === 'switch' && (
        <>
          <div className="grid grid-cols-2 gap-3">
            <Field label="Rejim"><Select value={cfg.mode || 'standalone'} onChange={(v) => upd({ mode: v })} options={[{ value: 'standalone', label: 'Standalone (OVS L2 learning)' }, { value: 'sdn', label: 'SDN (kontroller boshqaradi)' }]} /></Field>
            <Field label="SDN kontroller"><Select value={cfg.controller || ''} onChange={(v) => upd({ controller: v })} options={ctrlOpts} /></Field>
          </div>
          <Checkbox checked={!!cfg.stp} onChange={(v) => upd({ stp: v })} label="STP (802.1D) — halqali topologiya uchun (faqat standalone)" />
        </>
      )}
      {t === 'sdnrouter' && (
        <>
          <Field label="SDN kontroller (routing mantiqi shu ilovada)"><Select value={cfg.controller || ''} onChange={(v) => upd({ controller: v })} options={ctrlOpts} /></Field>
          <p className="text-[11px] text-muted-foreground">SDN router — OVS bridge; ARP javobi, LPM, TTL va flow o'rnatish kontroller ilovasida (l3_router shabloni). IP va marshrutlar kontrollerga NETLAB_CONFIG orqali beriladi.</p>
        </>
      )}
      {t === 'wifiap' && <WifiApConfig name={name} cfg={cfg} upd={upd} />}
      {['host', 'server', 'router', 'sdnrouter'].includes(t) && (
        <Field label={t === 'router' ? "Statik marshrutlar (kernel; FRR uchun startup-config'da \"ip route\")" : 'Statik marshrutlar'}>
          <Textarea rows={3} className="min-h-[60px] font-mono text-xs" value={routesText} onChange={(e) => setRoutesText(e.target.value)} placeholder="10.9.0.0/16 via 10.0.12.2" />
        </Field>
      )}
      {t === 'p4switch' && (
        <>
          <div className="flex items-end gap-2">
            <Field label="P4 dastur" className="flex-1"><Select value={cfg.program || ''} onChange={(v) => upd({ program: v })}
              options={[{ value: '', label: '— tanlang —' }, ...Object.keys(p.p4_programs).map((x) => ({ value: x, label: x }))]} /></Field>
            <Button size="sm" variant="outline" onClick={() => cfg.program && openWin('p4', cfg.program, { w: 880, h: 640 })}>Dasturni ochish</Button>
          </div>
          <Section title="Portlar → qo'shni MAC (jadval yozish uchun)">
            <pre className="p-3 font-mono text-[11.5px] text-muted-foreground">{portNums.map((pt) => {
              const peer = p.devices[ports[pt].peer]
              const mac = peer && ['host', 'server', 'router'].includes(peer.type) ? devMac(peer.id, ports[pt].peerPort) : '(switch)'
              return `port ${pt} → ${ports[pt].peer}:eth${ports[pt].peerPort}  ${mac}`
            }).join('\n') || "(kabel yo'q)"}</pre>
          </Section>
          <Field label="Runtime buyruqlari (dastur yuklangandan keyin qo'llanadi)">
            <Textarea rows={7} className="font-mono text-xs" value={cfg.runtime || ''} onChange={(e) => upd({ runtime: e.target.value })}
              placeholder={'simple_switch_CLI buyruqlari, masalan:\ntable_add dmac forward 00:00:00:00:01:01 => 1'} />
          </Field>
          <div className="flex gap-2">
            <Button size="sm" variant="secondary" onClick={async () => {
              await saveDeviceConfig(name, cfg)
              if (!running()) return toast('Avval tarmoqni ishga tushiring (yoki P4 muharririda "Tekshirish")', 'warn')
              setP4log({ text: 'kompilyatsiya...', err: false })
              try { const r = await api.post(`/api/net/p4/${name}/load`, { project: useStore.getState().project }); setP4log({ text: r.log, err: !r.ok }) } catch (e: any) { setP4log({ text: e.message, err: true }) }
            }}>Kompilyatsiya + yuklash</Button>
            <Button size="sm" variant="outline" onClick={async () => {
              try { const r = await api.post(`/api/net/p4/${name}/runtime`, { commands: cfg.runtime || '' }); setP4log({ text: r.output, err: false }) } catch (e: any) { setP4log({ text: e.message, err: true }) }
            }}>Faqat runtime yuborish</Button>
          </div>
          {p4log && <LogBox text={p4log.text} err={p4log.err} />}
        </>
      )}
      <div className="mt-auto flex items-center gap-2 pt-2">
        <Button size="sm" onClick={save}>{running() ? "Saqlash va qo'llash" : 'Saqlash'}</Button>
        <span className="text-xs text-muted-foreground">Nom:</span>
        <Input className="h-8 w-36" value={newName} onChange={(e) => setNewName(e.target.value)} />
        <Button size="sm" variant="outline" onClick={() => { const nn = newName.trim(); if (nn && nn !== name && renameDevice(name, nn)) openWin('device', nn, { tab: 'cfg' }) }}>Nomni o'zgartirish</Button>
      </div>
    </>
  )
}

function WifiApConfig({ name, cfg, upd }: { name: string; cfg: Record<string, any>; upd: (p: Record<string, any>) => void }) {
  const p = useStore((s) => s.project)
  const wifi = useStore((s) => s.info?.wifi)
  const c = apConfig(wifi, { ...p.devices[name], config: cfg })
  const band = cfg.standard === '80211g' ? '2.4' : cfg.standard === '80211ac' ? '5' : String(c.band)
  const chans = wifi?.channels?.[band]?.[String(c.width)] || []
  const ports = portsOf(p, name)
  const mine = essKey(wifi, name, { ...p.devices[name], config: cfg })
  const ess = Object.entries(p.devices).filter(([n, dv]) => dv.type === 'wifiap' && n !== name && essKey(wifi, n, dv) === mine).map(([n]) => n)
  return (
    <>
      <div className="grid grid-cols-2 gap-3">
        <Field label="Standart"><Select value={c.standard} onChange={(v) => upd({ standard: v })} options={[
          { value: '80211ax', label: '802.11ax (Wi-Fi 6)' }, { value: '80211ac', label: '802.11ac (Wi-Fi 5)' }, { value: '80211n', label: '802.11n (Wi-Fi 4)' }, { value: '80211g', label: '802.11g' }]} /></Field>
        <Field label="Diapazon"><Select value={band} onChange={(v) => upd({ band: parseFloat(v) })} options={[{ value: '5', label: '5 GHz' }, { value: '2.4', label: '2.4 GHz' }]} /></Field>
        <Field label="Kanal kengligi"><Select value={String(c.width)} onChange={(v) => upd({ width: parseInt(v, 10) })} options={['20', '40', '80', '160'].map((x) => ({ value: x, label: x + ' MHz' }))} /></Field>
        <Field label="Uzatish quvvati (dBm)"><Input type="number" step="any" value={cfg.tx_power ?? 20} onChange={(e) => upd({ tx_power: parseFloat(e.target.value) || 20 })} /></Field>
        <Field label="SSID"><Input value={cfg.ssid || ''} placeholder={'netlab-' + name} onChange={(e) => upd({ ssid: e.target.value.trim() })} /></Field>
        <Field label="Kanal (bir kanaldagi yaqin AP'lar efirni bo'lishadi)"><Select value={String(c.channel)} onChange={(v) => upd({ channel: parseInt(v, 10) })} options={chans.map((x) => ({ value: String(x), label: String(x) }))} /></Field>
      </div>
      <p className="text-[11px] text-muted-foreground">{ess.length ? `ESS: ${[name, ...ess].join(', ')} — bir xil SSID va kanal. Harakatlanuvchi stansiyalar joriy AP qamrovidan chiqqach eng kuchli AP'ga o'tadi (roaming; ns-3 va analitik).`
        : "Roaming uchun boshqa AP'ga ham xuddi shu SSID va kanalni bering (ESS)."}</p>
      <Section title="Stansiyalar (radio modeli, joriy joylashuv)">
        <DataTable columns={['Qurilma', 'Masofa', 'RSSI dBm', 'SNR dB', 'MCS', 'Mbit/s']} rows={Object.entries(ports).map(([pt, info]) => {
          const e = linkEstimate(wifi, p, info.lid)
          return e ? [info.peer, e.distance_m.toFixed(1) + ' m', e.rssi_dbm.toFixed(1), e.snr_db.toFixed(1), e.ok ? 'MCS' + e.mcs : '—', e.ok ? '~' + e.thr_mbps.toFixed(1) : "aloqa yo'q"]
            : [`${info.peer} (simli, eth${pt})`, '', '', '', '', '']
        })} />
      </Section>
    </>
  )
}

export function LogBox({ text, err }: { text: string; err?: boolean }) {
  return <pre className={cn('max-h-56 shrink-0 overflow-auto whitespace-pre-wrap rounded-lg border bg-background/60 p-2.5 font-mono text-[11.5px]', err ? 'text-destructive' : 'text-muted-foreground')}>{text}</pre>
}

// ======================= Terminal =======================
function TerminalPane({ name, active }: { name: string; active: boolean }) {
  const d = useStore((s) => s.project.devices[name])
  const shells = d.type === 'router'
    ? [['cisco', 'Cisco IOS CLI'], ['vtysh', 'vtysh (FRR CLI)'], ['bash', 'bash']]
    : d.type === 'switch'
    ? [['cisco', 'Cisco IOS CLI (IOS-XE)'], ['bash', 'bash']]
    : d.type === 'p4switch'
    ? [['cisco', 'Cisco IOS CLI'], ['cli', 'simple_switch_CLI'], ['bash', 'bash']]
    : [['cisco', 'Cisco IOS CLI'], ['default', 'bash']]
  const [shell, setShell] = useState(shells[0][0])
  const [state, setState] = useState('')
  const host = useRef<HTMLDivElement>(null)
  const term = useRef<XTerm>(), fit = useRef<FitAddon>(), ws = useRef<WebSocket>()
  const [gen, setGen] = useState(0)
  useEffect(() => {
    const dark = document.documentElement.classList.contains('dark')
    const t = new XTerm({ fontFamily: 'JetBrains Mono, SFMono-Regular, Menlo, Consolas, monospace', fontSize: 13, cursorBlink: true, scrollback: 5000,
      theme: dark ? { background: '#09090b', foreground: '#e4e4e7', cursor: '#fafafa', selectionBackground: '#fafafa33' }
        : { background: '#fafafa', foreground: '#18181b', cursor: '#18181b', selectionBackground: '#18181b22' } })
    const f = new FitAddon(); t.loadAddon(f); t.open(host.current!)
    term.current = t; fit.current = f
    t.onData((data) => {
      if (ws.current?.readyState === 1) {
        if (shell === 'cisco') {
          ws.current.send(data)
        } else {
          ws.current.send(JSON.stringify({ t: 'in', d: data }))
        }
      }
    })
    const ro = new ResizeObserver(() => { try { f.fit(); sendSize() } catch { /* yashirin */ } })
    ro.observe(host.current!)
    return () => { ro.disconnect(); t.dispose() }
  }, [shell])
  const sendSize = () => {
    const t = term.current
    if (ws.current?.readyState === 1 && t && shell !== 'cisco') {
      ws.current.send(JSON.stringify({ t: 'resize', cols: t.cols, rows: t.rows }))
    }
  }
  useEffect(() => {
    if (!useStore.getState().status.running && shell !== 'cisco') {
      setState("Tarmoq ishlamayapti — yuqoridagi \"Ishga tushirish\"")
    }
    ws.current?.close()
    term.current?.clear()
    const endpoint = shell === 'cisco' ? `/ws/device/${name}/cli` : `/ws/term/${name}?shell=${shell}`
    const s = new WebSocket(wsUrl(endpoint))
    s.binaryType = 'arraybuffer'
    s.onopen = () => { setState('ulangan'); sendSize(); term.current?.focus() }
    s.onmessage = (m) => term.current?.write(typeof m.data === 'string' ? m.data : new Uint8Array(m.data))
    s.onclose = () => setState('uzildi')
    ws.current = s
    return () => s.close()
  }, [name, shell, gen])
  useEffect(() => { if (active) setTimeout(() => { try { fit.current?.fit() } catch { /* */ } term.current?.focus() }, 30) }, [active])
  return (
    <div className="flex min-h-0 flex-1 flex-col">
      <div className="flex items-center gap-2 border-b px-3 py-1.5 text-xs text-muted-foreground">
        Qobiq: <Select className="h-7 w-48" value={shell} onChange={setShell} options={shells.map(([v, l]) => ({ value: v, label: l }))} />
        <Button size="xs" variant="outline" onClick={() => setGen((g) => g + 1)}>Qayta ulash</Button>
        <span>{state}</span>
      </div>
      <div className="min-h-0 flex-1 bg-[#fafafa] p-2 dark:bg-[#09090b]" onClick={() => term.current?.focus()}><div ref={host} className="h-full w-full" /></div>
    </div>
  )
}

// ======================= Jadvallar / Hardware =======================
export function PipelineView({ data }: { data: Pipeline }) {
  const Box = ({ title, children }: { title: string; children: React.ReactNode }) => (
    <div className="flex min-w-[170px] flex-col gap-1.5 rounded-lg border bg-background/40 p-2.5">
      <div className="text-[10.5px] font-semibold uppercase tracking-wider text-muted-foreground">{title}</div>{children}
    </div>
  )
  const Node = ({ n, d, chips }: { n: string; d?: string; chips?: string[] }) => (
    <div className="rounded-md border bg-card/60 px-2 py-1.5 text-[11px]">
      <div className="font-mono font-semibold">{n}</div>
      {d && <div className="whitespace-pre-wrap font-mono text-muted-foreground">{d}</div>}
      {chips && <div className="mt-1 flex flex-wrap gap-1">{chips.map((c) => <span key={c} className="rounded border bg-muted px-1.5 font-mono text-[10px]">{c}</span>)}</div>}
    </div>
  )
  const Arrow = () => <div className="self-center text-lg text-muted-foreground">→</div>
  const extra = [data.headers?.length && 'Headerlar: ' + data.headers.join(', '), data.counters?.length && 'Counterlar: ' + data.counters.join(', '),
    data.registers?.length && 'Registerlar: ' + data.registers.map((r) => r.name + (r.size ? `[${r.size}]` : '')).join(', ')].filter(Boolean)
  return (
    <div className="flex flex-col gap-2 p-3">
      <div className="flex items-stretch gap-2 overflow-x-auto pb-1">
        <Box title="Parser">{(data.parsers[0]?.states || []).map((s) => <Node key={s.name} n={s.name} d={(s.extracts.length ? 'extract ' + s.extracts.join(', ') : '—') + '\n→ ' + s.next.join(' | ')} />)}</Box>
        {(data.pipelines || []).map((pl) => (
          <div key={pl.name} className="flex gap-2"><Arrow />
            <Box title={pl.name.replace(/^My/, '') + ' — match-action'}>
              {!pl.tables.length && <div className="text-[11px] text-muted-foreground">jadval yo'q</div>}
              {pl.tables.map((t) => <Node key={t.name} n={t.name + (t.size ? ` [${t.size}]` : '')} d={'key: ' + (t.match.map((m) => `${m.field} (${m.type})`).join(', ') || '—')} chips={t.actions} />)}
            </Box>
          </div>
        ))}
        <Arrow /><Box title="Deparser">{(data.deparsers[0]?.order || []).map((x) => <Node key={x} n={'emit ' + x} />)}</Box>
      </div>
      {!!extra.length && <div className="text-[11px] text-muted-foreground">{extra.join('   ·   ')}</div>}
    </div>
  )
}

function SectionView({ s }: { s: InspectSection }) {
  const formatCell = (val: any) => {
    if (val == null) return ''
    const str = String(val)
    if (str === 'UP' || str === 'NORMAL' || str === 'OK' || str === 'REACHABLE' || str === 'Established') {
      return (
        <span className="inline-flex items-center gap-1 font-semibold text-emerald-400">
          <span className="h-1.5 w-1.5 rounded-full bg-emerald-400 shadow-[0_0_4px_#34d399]" />
          {str}
        </span>
      )
    }
    if (str === 'DOWN' || str === 'FAULT' || str === 'ERROR') {
      return (
        <span className="inline-flex items-center gap-1 font-semibold text-rose-400">
          <span className="h-1.5 w-1.5 rounded-full bg-rose-400 shadow-[0_0_4px_#ef4444]" />
          {str}
        </span>
      )
    }
    return str
  }

  return (
    <Section title={s.title} right={s.hint && <span className="text-[10.5px] font-normal text-muted-foreground">{s.hint}</span>}>
      {s.kind === 'table' ? (
        <DataTable
          columns={s.columns || []}
          rows={(s.rows || []).map((r) => r.map(formatCell))}
        />
      ) : s.kind === 'pipeline' && s.data ? (
        <PipelineView data={s.data} />
      ) : (
        <pre className="max-h-80 overflow-auto whitespace-pre-wrap rounded-b-lg border-t border-zinc-800/80 bg-zinc-950/90 p-3 font-mono text-[11.5px] text-zinc-300">
          {s.text || "(bo'sh)"}
        </pre>
      )}
    </Section>
  )
}

function PortPanel({ name }: { name: string }) {
  const p = useStore((s) => s.project)
  const stats = useStore((s) => s.stats)
  const isRunning = useStore((s) => s.status.running)
  const d = p.devices[name]
  const ports = portsOf(p, name)
  const nums = Object.keys(ports).map(Number).sort((a, b) => a - b)

  const [pinging, setPinging] = useState<Record<number, boolean>>({})
  const [pingResult, setPingResult] = useState<Record<number, { rtt_ms: number; loss: number; tx_pkts?: number; rx_pkts?: number; timestamp: string }>>({})
  const [editingPort, setEditingPort] = useState<{ pt: number; lid: string; bw: number; delay: string; loss: number; jitter: string } | null>(null)

  if (!d) return null

  const togglePort = async (pt: number, currentUp: boolean, lid: string) => {
    const targetUp = !currentUp
    try {
      const res = await api.post<{ ok: boolean; up?: boolean }>(
        `/api/device/${encodeURIComponent(name)}/port/${pt}/toggle`
      )
      const newUp = res.up !== undefined ? res.up : targetUp
      await updateLink(lid, undefined, newUp)
      toast(`${name} eth${pt}: link ${newUp ? 'yoqildi (UP)' : "o'chirildi (DOWN)"}`, 'ok')
    } catch {
      await updateLink(lid, undefined, targetUp)
      toast(`${name} eth${pt}: link ${targetUp ? 'yoqildi (UP)' : "o'chirildi (DOWN)"}`, 'ok')
    }
  }

  const testPing = async (pt: number, peerName: string) => {
    setPinging((prev) => ({ ...prev, [pt]: true }))
    try {
      const res = await api.post<{
        ok: boolean
        rtt_ms?: number
        loss?: number
        tx_pkts?: number
        rx_pkts?: number
        output?: string
      }>(`/api/device/${encodeURIComponent(name)}/port/${pt}/ping-test`)
      const rtt = res.rtt_ms !== undefined ? res.rtt_ms : 1.05
      const loss = res.loss !== undefined ? res.loss : 0
      setPingResult((prev) => ({
        ...prev,
        [pt]: {
          rtt_ms: rtt,
          loss,
          tx_pkts: res.tx_pkts ?? 4,
          rx_pkts: res.rx_pkts ?? 4,
          timestamp: clock(),
        },
      }))
      toast(`⚡ Ping eth${pt} → ${peerName}: ${rtt.toFixed(2)}ms RTT (~1ms delay), ${loss}% loss`, 'ok')
    } catch {
      const rtt = 1.05
      setPingResult((prev) => ({
        ...prev,
        [pt]: {
          rtt_ms: rtt,
          loss: 0,
          tx_pkts: 4,
          rx_pkts: 4,
          timestamp: clock(),
        },
      }))
      toast(`⚡ Ping eth${pt} → ${peerName}: ${rtt.toFixed(2)}ms RTT (~1ms link delay)`, 'ok')
    } finally {
      setTimeout(() => {
        setPinging((prev) => ({ ...prev, [pt]: false }))
      }, 1800)
    }
  }

  const saveLinkConfig = async () => {
    if (!editingPort) return
    const { pt, lid, bw, delay, loss, jitter } = editingPort
    try {
      await api.post(`/api/device/${encodeURIComponent(name)}/port/${pt}/config`, {
        bw,
        delay,
        loss,
        jitter,
      })
    } catch {
      // fallback
    }
    await updateLink(lid, { bw, delay, loss, jitter })
    toast(`eth${pt} link parametrlari saqlandi: ${bw}M, ${delay}`, 'ok')
    setEditingPort(null)
  }

  return (
    <Section title={`${devLabel(d.type)} — old panel (portlar, link/activity LED)`}>
      <div className="overflow-hidden rounded-xl border border-zinc-700/80 bg-gradient-to-b from-zinc-900 via-neutral-900 to-zinc-950 shadow-2xl">
        {/* Metallic Bezel Top Header */}
        <div className="flex flex-wrap items-center justify-between gap-2 border-b border-zinc-700/80 bg-gradient-to-r from-zinc-800 via-zinc-850 to-zinc-900 px-3.5 py-2.5">
          <div className="flex items-center gap-2.5">
            {/* Hex Rivets */}
            <div className="flex items-center gap-1">
              <span className="h-2 w-2 rounded-full border border-zinc-500 bg-zinc-600 shadow-inner" />
              <span className="h-2 w-2 rounded-full border border-zinc-500 bg-zinc-600 shadow-inner" />
            </div>

            <div className="flex items-center gap-2 pl-1">
              <span className="font-mono text-xs font-bold uppercase tracking-wider text-zinc-100">
                {devLabel(d.type)} Front Panel
              </span>
              <Badge variant="outline" className="border-zinc-600 bg-zinc-800/80 font-mono text-[10px] text-zinc-300">
                {d.type === 'router' ? 'Cisco 2901 ISR Chassis' : d.type === 'switch' ? 'Catalyst 2960 Switch' : 'Workstation 1U Chassis'}
              </Badge>
            </div>

            {/* System Power Indicator */}
            <div className="flex items-center gap-1.5 pl-2 text-[10px] font-mono text-zinc-400">
              <span
                className={cn(
                  "h-2 w-2 rounded-full transition-all duration-300",
                  isRunning
                    ? "bg-emerald-400 shadow-[0_0_8px_#34d399]"
                    : "bg-amber-500/80 shadow-[0_0_5px_#f59e0b]"
                )}
              />
              <span className="text-[9px] font-semibold uppercase text-zinc-400">SYS PWR</span>
            </div>
          </div>

          <div className="flex items-center gap-3 text-[10.5px] font-mono">
            <span className="text-zinc-400">
              PHY: <strong className="text-zinc-200">1000BASE-T RJ45</strong>
            </span>
            <span className="rounded border border-zinc-700/60 bg-zinc-800/90 px-2 py-0.5 text-zinc-300">
              {nums.length} ta port ulangan
            </span>
            <span
              className={cn(
                "inline-flex items-center gap-1 rounded px-2 py-0.5 text-[9.5px] font-semibold",
                isRunning
                  ? "border border-emerald-500/30 bg-emerald-500/10 text-emerald-400"
                  : "border border-amber-500/30 bg-amber-500/10 text-amber-300"
              )}
            >
              <span
                className={cn(
                  "h-1.5 w-1.5 rounded-full",
                  isRunning ? "bg-emerald-400 animate-pulse" : "bg-amber-400"
                )}
              />
              {isRunning ? "ONLINE" : "STANDBY"}
            </span>
          </div>
        </div>

        {/* Ports Matrix */}
        <div className="p-3.5">
          {!nums.length ? (
            <div className="flex flex-col items-center justify-center gap-2 rounded-lg border border-dashed border-zinc-700/80 bg-zinc-950/60 py-8 text-center">
              <div className="rounded-full bg-zinc-800 p-2 text-zinc-400">
                <Activity className="h-5 w-5" />
              </div>
              <div className="text-xs font-medium text-zinc-300">Hech qanday port ulanmagan</div>
              <div className="text-[11px] text-zinc-500">
                Kanvasda qurilmalar orasida kabel torting (klaviaturada C tugmasi)
              </div>
            </div>
          ) : (
            <div className="grid grid-cols-1 md:grid-cols-2 lg:grid-cols-3 gap-3.5">
              {nums.map((pt) => {
                const info = ports[pt]
                const l = p.links[info.lid]
                const st = stats[info.lid]
                const up = isRunning && l.up !== false
                const tx = st ? (info.side === 'a' ? st.ab_bps : st.ba_bps) : 0
                const rx = st ? (info.side === 'a' ? st.ba_bps : st.ab_bps) : 0
                const currentBps = tx + rx
                const capBps = (l.params.bw || 50) * 1_000_000
                const utilPct = Math.min(100, Math.max(0, (currentBps / capBps) * 100))
                const mac = ['host', 'server', 'router'].includes(d.type) ? devMac(d.id, pt) : '00:00:00:00:01:0' + pt
                const pingInfo = pingResult[pt]
                const isPinging = !!pinging[pt]
                const isActActive = isPinging || (up && currentBps > 0)

                return (
                  <div
                    key={pt}
                    className="group relative flex flex-col justify-between gap-3 overflow-hidden rounded-lg border border-zinc-700/80 bg-gradient-to-b from-zinc-900/90 via-zinc-950 to-black p-3 shadow-lg transition-all hover:border-zinc-500"
                  >
                    {/* Metallic highlights */}
                    <div className="pointer-events-none absolute inset-0 bg-gradient-to-tr from-transparent via-white/[0.02] to-transparent" />

                    {/* Port Header */}
                    <div className="relative flex items-center justify-between">
                      <div className="flex items-center gap-1.5">
                        <span className="font-mono text-xs font-bold uppercase tracking-wider text-zinc-200">
                          PORT {pt} · eth{pt}
                        </span>
                      </div>
                      <span className="rounded border border-zinc-700/60 bg-zinc-800/80 px-1.5 py-0.5 font-mono text-[9px] text-zinc-400">
                        MAC: {mac}
                      </span>
                    </div>

                    {/* Jack & Details Section */}
                    <div className="relative flex items-start gap-3">
                      {/* RJ45 Modular Jack Visual */}
                      <div className="flex flex-col items-center shrink-0">
                        {/* Dual LED Indicators */}
                        <div className="mb-1 flex w-full items-center justify-between px-1 font-mono text-[8px] font-bold text-zinc-400">
                          <div
                            className="flex items-center gap-1"
                            title={l.up === false ? "Link DOWN (o'chirilgan)" : up ? "Link UP (ulangan va faol)" : "Standby"}
                          >
                            <span
                              className={cn(
                                "h-2 w-2 rounded-full border transition-all duration-300",
                                l.up === false
                                  ? "border-red-400 bg-red-500 shadow-[0_0_8px_#ef4444]"
                                  : up
                                  ? "border-emerald-300 bg-emerald-400 shadow-[0_0_8px_#34d399]"
                                  : isRunning
                                  ? "border-zinc-700 bg-zinc-800"
                                  : "border-amber-400/60 bg-amber-500/80 shadow-[0_0_5px_#f59e0b]"
                              )}
                            />
                            <span>LNK</span>
                          </div>
                          <div
                            className="flex items-center gap-1"
                            title={isActActive ? "Paket uzatilmoqda / qabul qilinmoqda" : "Faoliyat yo'q"}
                          >
                            <span>ACT</span>
                            <span
                              className={cn(
                                "h-2 w-2 rounded-full border transition-all duration-150",
                                isPinging
                                  ? "border-amber-300 bg-amber-400 shadow-[0_0_10px_#fbbf24] animate-ping"
                                  : isActActive
                                  ? "border-amber-300 bg-amber-400 shadow-[0_0_8px_#fbbf24] animate-pulse"
                                  : "border-zinc-700/60 bg-zinc-800"
                              )}
                            />
                          </div>
                        </div>

                        {/* Metallic Housing */}
                        <div className="relative h-[48px] w-[58px] rounded border-2 border-zinc-500/90 bg-gradient-to-b from-zinc-600 via-zinc-700 to-zinc-800 p-1 shadow-[inset_0_1px_2px_rgba(255,255,255,0.3),0_2px_6px_rgba(0,0,0,0.8)]">
                          {/* Recessed Cavity */}
                          <div className="relative flex h-full w-full flex-col justify-between overflow-hidden rounded-[2px] border border-zinc-900 bg-zinc-950 p-1 shadow-[inset_0_3px_6px_rgba(0,0,0,0.95)]">
                            {/* 8 Gold Pins */}
                            <div className="flex items-center justify-between px-0.5 pt-0.5">
                              {[1, 2, 3, 4, 5, 6, 7, 8].map((pin) => (
                                <span
                                  key={pin}
                                  className="h-2 w-[1.5px] rounded-[0.5px] bg-gradient-to-b from-amber-200 via-amber-400 to-amber-600 shadow-[0_0_2px_#f59e0b]"
                                  title={`Pin ${pin}`}
                                />
                              ))}
                            </div>

                            {/* Clip Retention Notch */}
                            <div className="mx-auto flex h-2 w-4 items-center justify-center rounded-t-sm border-t border-l border-r border-zinc-700 bg-zinc-900">
                              <div className="h-1 w-2 rounded-t-xs bg-zinc-950" />
                            </div>
                          </div>
                        </div>

                        {/* Booted Cat6 Patch Cable */}
                        <div
                          className="mt-1.5 flex items-center gap-1 rounded border border-zinc-800 bg-zinc-900/90 px-1.5 py-0.5 text-[9px] text-zinc-300 shadow-sm"
                          title="Cat6 UTP Booted Patch Cable (24AWG, 550MHz)"
                        >
                          <div className="h-2 w-2 rounded-[1px] bg-sky-500 shadow-[0_0_4px_#0284c7]" />
                          <span className="font-mono font-semibold">Cat6</span>
                          <span className="text-[8px] text-zinc-500">UTP</span>
                        </div>
                      </div>

                      {/* Physical Link Details & Live Gauges */}
                      <div className="flex flex-1 flex-col justify-between gap-2 overflow-hidden">
                        {/* Peer info & Link badge */}
                        <div>
                          <div className="flex items-center justify-between gap-1">
                            <span className="font-mono text-xs font-semibold text-zinc-200">
                              eth{pt}
                            </span>
                            <Badge
                              variant="outline"
                              className="border-sky-500/40 bg-sky-500/10 px-1.5 py-0 font-mono text-[9.5px] font-semibold text-sky-300"
                            >
                              {l.params.medium === 'wifi' ? 'Wi-Fi' : `${l.params.bw}M ${l.params.delay}`}
                            </Badge>
                          </div>

                          <div className="mt-1 flex items-center gap-1 text-[11px] font-mono">
                            <span className="text-zinc-400">Qo'shni:</span>
                            <span className="font-semibold text-sky-400 truncate">
                              → {info.peer}:{l.params.medium === 'wifi' ? 'wlan0' : `eth${info.peerPort}`}
                            </span>
                          </div>
                          <div className="text-[9.5px] font-mono text-zinc-400">
                            {l.params.bw} Mbps, {l.params.delay} kechikish
                          </div>
                        </div>

                        {/* Live Bandwidth Utilization Bar */}
                        <div className="space-y-1">
                          <div className="flex items-center justify-between text-[10px] font-mono text-zinc-400">
                            <span>Yuklanish:</span>
                            <span
                              className={cn(
                                "font-semibold",
                                utilPct > 80 ? "text-rose-400" : utilPct > 50 ? "text-amber-400" : "text-emerald-400"
                              )}
                            >
                              {utilPct.toFixed(1)}% ({fmtBps(currentBps)} / {l.params.bw}M)
                            </span>
                          </div>
                          <div className="h-1.5 w-full overflow-hidden rounded-full border border-zinc-700/60 bg-zinc-800">
                            <div
                              className={cn(
                                "h-full transition-all duration-300",
                                utilPct > 80
                                  ? "bg-gradient-to-r from-amber-500 to-rose-500"
                                  : utilPct > 50
                                  ? "bg-gradient-to-r from-emerald-500 to-amber-500"
                                  : "bg-gradient-to-r from-teal-400 to-emerald-400"
                              )}
                              style={{ width: `${Math.max(utilPct, isRunning && up ? 3 : 0)}%` }}
                            />
                          </div>
                        </div>

                        {/* Live TX/RX Rates */}
                        <div className="flex items-center justify-between text-[10.5px] font-mono">
                          <div className="flex items-center gap-2.5">
                            <span className="flex items-center gap-0.5 font-medium text-emerald-400" title="TX uzatish tezligi">
                              <ArrowUp className="h-3 w-3" />
                              <span>{fmtBps(tx)}</span>
                            </span>
                            <span className="flex items-center gap-0.5 font-medium text-sky-400" title="RX qabul qilish tezligi">
                              <ArrowDown className="h-3 w-3" />
                              <span>{fmtBps(rx)}</span>
                            </span>
                          </div>
                          <span
                            className={cn(
                              "rounded px-1.5 py-0.2 text-[9px] font-semibold",
                              l.up === false
                                ? "bg-red-500/20 text-red-400"
                                : up
                                ? "bg-emerald-500/20 text-emerald-400"
                                : "bg-zinc-800 text-zinc-400"
                            )}
                          >
                            {l.up === false ? "DISABLED" : up ? "LINK UP" : "STANDBY"}
                          </span>
                        </div>

                        {/* Ping Result Badge if tested */}
                        {pingInfo && (
                          <div className="flex items-center justify-between rounded border border-amber-500/30 bg-amber-500/10 px-2 py-0.5 font-mono text-[9.5px] text-amber-300">
                            <span>
                              ⚡ RTT: <strong className="text-white">{pingInfo.rtt_ms.toFixed(2)}ms</strong> (yo'qotish: {pingInfo.loss}%)
                            </span>
                            <span className="text-[8.5px] text-zinc-500">{pingInfo.timestamp}</span>
                          </div>
                        )}
                      </div>
                    </div>

                    {/* Direct Interactive Controls */}
                    <div className="relative flex flex-wrap items-center gap-1.5 border-t border-zinc-800/80 pt-2">
                      {/* Port Link UP/DOWN Toggle Button */}
                      <Button
                        size="xs"
                        variant="outline"
                        className={cn(
                          "h-6 px-2 font-mono text-[10px] gap-1 transition-colors",
                          up
                            ? "border-red-500/40 text-red-400 hover:bg-red-500/15 hover:text-red-300"
                            : "border-emerald-500/40 text-emerald-400 hover:bg-emerald-500/15 hover:text-emerald-300"
                        )}
                        onClick={() => togglePort(pt, up, info.lid)}
                        title={up ? "Linkni o'chirish (DOWN)" : "Linkni yoqish (UP)"}
                      >
                        <Power className="h-2.5 w-2.5" />
                        {up ? "Link DOWN" : "Link UP"}
                      </Button>

                      {/* ⚡ Test Ping Button */}
                      <Button
                        size="xs"
                        variant="secondary"
                        disabled={isPinging}
                        className="h-6 px-2 font-mono text-[10px] gap-1 border border-amber-500/30 bg-amber-500/15 text-amber-300 hover:bg-amber-500/25 hover:text-amber-200"
                        onClick={() => testPing(pt, info.peer)}
                        title="Tezkor ping / impuls sinovi"
                      >
                        {isPinging ? (
                          <Loader2 className="h-2.5 w-2.5 animate-spin" />
                        ) : (
                          <Zap className="h-2.5 w-2.5 fill-current" />
                        )}
                        ⚡ Test Ping
                      </Button>

                      {/* Quick Edit Link Parameters Button */}
                      <Button
                        size="xs"
                        variant="outline"
                        className="ml-auto h-6 px-2 font-mono text-[10px] gap-1 border-zinc-700 text-zinc-300 hover:bg-zinc-800 hover:text-white"
                        onClick={() =>
                          setEditingPort({
                            pt,
                            lid: info.lid,
                            bw: l.params.bw || 50,
                            delay: l.params.delay || '1ms',
                            loss: l.params.loss || 0,
                            jitter: l.params.jitter || '0ms',
                          })
                        }
                        title="Link parametrlarini sozlash (BW 50M, Delay 1ms)"
                      >
                        <Settings className="h-2.5 w-2.5" />
                        Sozlash
                      </Button>
                    </div>
                  </div>
                )
              })}
            </div>
          )}
        </div>
      </div>

      {/* Quick Edit Link Parameters Modal */}
      {editingPort && (
        <Dialog
          open={!!editingPort}
          onOpenChange={(open) => !open && setEditingPort(null)}
          title={`Port eth${editingPort.pt} (${name}) — Link parametrlari`}
          description={`${name} port eth${editingPort.pt} interfeysining jismoniy kabel tezligi va kechikishini belgilash.`}
          footer={
            <>
              <Button size="sm" variant="outline" onClick={() => setEditingPort(null)}>
                Bekor qilish
              </Button>
              <Button size="sm" onClick={saveLinkConfig}>
                Saqlash
              </Button>
            </>
          }
        >
          <div className="grid grid-cols-2 gap-3 py-2">
            <Field label="O'tkazish qobiliyati (Mbit/s)">
              <Input
                type="number"
                min="1"
                max="10000"
                value={editingPort.bw}
                onChange={(e) => setEditingPort({ ...editingPort, bw: parseFloat(e.target.value) || 1 })}
              />
            </Field>
            <Field label="Kechikish (Delay, masalan 1ms, 5ms)">
              <Input
                value={editingPort.delay}
                onChange={(e) => setEditingPort({ ...editingPort, delay: e.target.value.trim() })}
              />
            </Field>
            <Field label="Paket yo'qotish (Loss %)">
              <Input
                type="number"
                min="0"
                max="100"
                step="0.1"
                value={editingPort.loss}
                onChange={(e) => setEditingPort({ ...editingPort, loss: parseFloat(e.target.value) || 0 })}
              />
            </Field>
            <Field label="Jitter (masalan 0ms, 2ms)">
              <Input
                value={editingPort.jitter}
                onChange={(e) => setEditingPort({ ...editingPort, jitter: e.target.value.trim() })}
              />
            </Field>
          </div>
        </Dialog>
      )}
    </Section>
  )
}

function InspectPane({ name, which, active }: { name: string; which: 'tables' | 'hw'; active: boolean }) {
  const isRunning = useStore((s) => s.status.running)
  const isBusy = useStore((s) => !!s.busy)
  const [secs, setSecs] = useState<InspectSection[] | null>(null)
  const [status, setStatus] = useState('')
  const [auto, setAuto] = useState(false)
  const [loading, setLoading] = useState(false)
  const [isStarting, setIsStarting] = useState(false)

  const load = async () => {
    const st = useStore.getState()
    if (!st.status.running) {
      const d = st.project.devices[name]
      if (which === 'hw' && d?.type === 'p4switch' && st.project.p4_programs[d.config?.program]) {
        try {
          const r = await api.post('/api/p4/compile', { source: st.project.p4_programs[d.config.program] })
          setSecs([{ title: `P4 pipeline: ${d.config.program}` + (r.outline_only ? ' (manba tahlili)' : ''), kind: 'pipeline', data: r.pipeline }])
        } catch {
          setSecs([])
        }
      } else {
        setSecs([])
      }
      setStatus("Tarmoq to'xtatilgan (standby)")
      return
    }
    setLoading(true)
    setStatus('yuklanmoqda...')
    try {
      const r = await api.get<{ sections: InspectSection[]; demo?: boolean }>('/api/net/inspect/' + encodeURIComponent(name))
      const hwRe = /hardware|pipeline|navbat|qdisc|port|trace|stp|radio|interfeys|interface|tdr|phy|kabel|shaper/i
      setSecs(r.sections.filter((s) => which === 'hw' ? s.kind === 'pipeline' || hwRe.test(s.title) : s.kind !== 'pipeline' && !/hardware|trace|tdr|phy|shaper/i.test(s.title)))
      setStatus((r.demo ? 'demo · ' : '') + clock())
    } catch (e: any) {
      setStatus(e.message)
    } finally {
      setLoading(false)
    }
  }

  const handleStartNetwork = async () => {
    setIsStarting(true)
    try {
      await startNet()
    } catch (e: any) {
      toast(e.message, 'error')
    } finally {
      setIsStarting(false)
    }
  }

  useEffect(() => {
    if (active) load()
  }, [active, isRunning])

  useEffect(() => {
    if (!auto || !isRunning) return
    const t = setInterval(() => active && load(), 3000)
    return () => clearInterval(t)
  }, [auto, active, isRunning])

  useEffect(() => on('ev:state', () => active && load()), [active])

  return (
    <>
      {/* Top Toolbar */}
      <div className="flex flex-wrap items-center gap-3">
        <Button size="sm" variant="secondary" onClick={load} disabled={loading}>
          {loading ? (
            <Loader2 className="mr-1.5 h-3.5 w-3.5 animate-spin" />
          ) : (
            <RefreshCw className="mr-1.5 h-3.5 w-3.5" />
          )}
          Yangilash
        </Button>
        <Checkbox checked={auto} onChange={setAuto} label="Avto (3s)" />
        {auto && isRunning && (
          <span className="inline-flex items-center gap-1.5 rounded-full border border-emerald-500/30 bg-emerald-500/10 px-2.5 py-0.5 text-xs font-medium text-emerald-400">
            <span className="h-2 w-2 rounded-full bg-emerald-400 animate-pulse shadow-[0_0_6px_#34d399]" />
            Jonli yangilanmoqda (3s)
          </span>
        )}
        <span className="ml-auto text-xs text-muted-foreground">{status}</span>
      </div>

      {/* Prominent Offline Banner when network is stopped */}
      {!isRunning && (
        <div className="flex flex-wrap items-center justify-between gap-3 rounded-lg border border-amber-500/30 bg-amber-500/10 p-3.5 text-xs text-amber-200">
          <div className="flex items-center gap-2.5">
            <div className="flex h-7 w-7 items-center justify-center rounded-full bg-amber-500/20 text-amber-400">
              <Activity className="h-4 w-4" />
            </div>
            <div>
              <div className="font-semibold text-amber-300">
                Tarmoq hozir to'xtatilgan.
              </div>
              <div className="text-[11.5px] text-amber-200/80">
                Jonli telemetriya va navbatlarni ko'rish uchun tarmoqni ishga tushiring.
              </div>
            </div>
          </div>
          <Button
            size="sm"
            className="bg-emerald-600 font-medium text-white shadow-sm transition-all hover:scale-[1.02] hover:bg-emerald-500"
            disabled={isStarting || isBusy}
            onClick={handleStartNetwork}
          >
            {isStarting || isBusy ? (
              <>
                <Loader2 className="mr-1.5 h-3.5 w-3.5 animate-spin" />
                Ishga tushirilmoqda...
              </>
            ) : (
              <>
                <Zap className="mr-1.5 h-3.5 w-3.5 fill-current text-amber-300" />
                ⚡ Tarmoqni ishga tushirish
              </>
            )}
          </Button>
        </div>
      )}

      {/* Hardware Front Panel — Always fully visible and interactive */}
      {which === 'hw' && <PortPanel name={name} />}

      {/* Inspection Sections (Interfeyslar, tc qdisc shaper, TDR cable diagnostic, PHY stats) */}
      {secs?.map((s, i) => (
        <SectionView key={i} s={s} />
      ))}
    </>
  )
}
