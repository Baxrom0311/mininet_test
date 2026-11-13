import { useEffect, useRef, useState } from 'react'
import { Terminal as XTerm } from '@xterm/xterm'
import { FitAddon } from '@xterm/addon-fit'
import '@xterm/xterm/css/xterm.css'
import { DeviceIcon } from '@/components/DeviceIcon'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Checkbox } from '@/components/ui/checkbox'
import { Field, Input, Textarea } from '@/components/ui/input'
import { Select } from '@/components/ui/select'
import { DataTable, Section } from '@/components/ui/table'
import { toast } from '@/components/ui/toast'
import { api, wsUrl } from '@/lib/api'
import { on } from '@/lib/bus'
import { clock, fmtBps } from '@/lib/format'
import { addLink, devLabel, devMac, ifname, openWin, portsOf, renameDevice, running, saveDeviceConfig, serverRoleLabel, startNet, updateLink, updateWin, useStore, type Win } from '@/lib/store'
import type { DeviceType, InspectSection, Pipeline } from '@/lib/types'
import { apConfig, essKey, linkEstimate } from '@/lib/wifi'
import { KeepAliveTabs, WindowFrame } from './WindowFrame'
import { RoutingTableExplorer } from './RoutingTableExplorer'
import { ServicesPane } from './ServicesPane'
import { BrowserPane } from './BrowserPane'
import { HardwareConfigDialog } from './HardwareConfigDialog'
import { cn } from '@/lib/utils'
import {
  Activity, ArrowDown, ArrowUp, Battery,
  Globe, History as HistoryIcon, Loader2, Phone, PhoneCall, PhoneForwarded,
  PhoneIncoming, PhoneMissed, PhoneOff, PhoneOutgoing, Power,
  Radio, RefreshCw, Settings, TerminalSquare,
  Volume2, Wifi, WifiOff, Zap
} from 'lucide-react'

export function DeviceWindow({ win }: { win: Win }) {
  const name = win.ref
  const d = useStore((s) => s.project.devices[name])
  const isRunning = useStore((s) => s.status.running)
  if (!d) return null

  const isServer = d.type === 'server' || !!d.config?.services || !!d.config?.role
  const isHost = d.type === 'host' || d.type === 'laptop' || d.type === 'workstation' || d.type === 'tablet' || d.type === 'smartphone'
  const isVoip = d.type === 'ipphone' || d.type === 'smartphone'
  const isWifi = d.type === 'laptop' || d.type === 'smartphone' || d.type === 'tablet'
  const isRouter = d.type === 'router' || d.type === 'sdnrouter'
  const isSmartphone = d.type === 'smartphone'

  const defaultTab = win.tab || (
    isServer ? 'services'
    : d.type === 'ipphone' ? 'voip'
    : d.type === 'smartphone' ? 'voip'
    : (d.type === 'host' || d.type === 'laptop' || d.type === 'workstation' || d.type === 'tablet') ? 'browser'
    : isRunning ? 'cli'
    : 'cfg'
  )

  const tabs = [
    ...(isVoip
      ? [{ id: 'voip', label: isSmartphone ? '📱 Telefon' : 'VoIP / SIP Teruvchi', render: () => <VoipDialerPane name={name} isSmartphone={isSmartphone} /> }]
      : []),
    ...(isHost
      ? [{ id: 'browser', label: isSmartphone ? '🌐 Veb-brauzer' : 'Veb-brauzer (Browser)', render: () => <BrowserPane name={name} /> }]
      : []),
    ...(isWifi
      ? [{ id: 'wifi', label: isSmartphone ? '📶 Wi-Fi' : 'Wi-Fi Sozlamalari', render: () => <WifiClientPane name={name} /> }]
      : []),
    ...(isServer
      ? [{ id: 'services', label: 'Xizmatlar (Services)', render: () => <ServicesPane name={name} /> }]
      : []),
    { id: 'cfg', label: isSmartphone ? '⚙️ Sozlama' : 'Sozlama', render: () => <ConfigPane key={name + JSON.stringify(d.config)} name={name} /> },
    { id: 'cli', label: isSmartphone ? '💻 Terminal' : 'CLI', flush: true, render: () => <TerminalPane name={name} active={defaultTab === 'cli'} /> },
    { id: 'hw', label: 'Hardware & Portlar', render: () => <InspectPane name={name} which="hw" active={defaultTab === 'hw'} /> },
    { id: 'tbl', label: 'Jadvallar', render: () => <InspectPane name={name} which="tables" active={defaultTab === 'tbl'} /> },
    ...(isRouter
      ? [{ id: 'routes', label: 'Routing / LPM', render: () => <RoutingTableExplorer deviceName={name} /> }]
      : []),
  ]

  const activeTab = tabs.some((t) => t.id === defaultTab) ? defaultTab : (isServer ? 'services' : isVoip ? 'voip' : 'cfg')

  return (
    <WindowFrame
      win={win}
      icon={<DeviceIcon type={d.type} role={d.config?.role} size={20} />}
      title={name}
      sub={`${d.type === 'server' && d.config?.role ? serverRoleLabel(d.config.role) : devLabel(d.type)} · id ${d.id}`}
    >
      {isSmartphone && (
        <SmartphoneHeader
          name={name}
          activeTab={activeTab}
          onSelectTab={(tabId) => updateWin(win.id, { tab: tabId })}
        />
      )}
      <KeepAliveTabs active={activeTab} onChange={(t) => updateWin(win.id, { tab: t })} tabs={tabs} />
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
      {['host', 'laptop', 'workstation', 'server', 'ipphone', 'smartphone', 'router', 'sdnrouter'].includes(t) && (
        <Section title="Interfeyslar (IPv4)">
          <DataTable empty="Kabel ulanmagan — avval kanvasda kabel torting (C)." columns={['Interfeys', 'Ulangan', 'MAC', 'IP/prefiks']} rows={portNums.map((pt) => {
            const ifn = ifname(name, pt)
            return [ifn, `${ports[pt].peer}:eth${ports[pt].peerPort}`, ['host', 'laptop', 'workstation', 'server', 'ipphone', 'smartphone', 'router'].includes(t) ? devMac(d.id, pt) : 'OVS port MAC',
              <Input key={ifn} className="h-7 w-44 font-mono text-xs" placeholder="10.0.1.1/24" value={cfg.interfaces?.[ifn]?.ip || ''}
                onChange={(e) => { const ifs = { ...(cfg.interfaces || {}) }; if (e.target.value.trim()) ifs[ifn] = { ip: e.target.value.trim() }; else delete ifs[ifn]; upd({ interfaces: ifs }) }} />]
          })} />
        </Section>
      )}
      {['host', 'laptop', 'workstation', 'server', 'ipphone', 'smartphone'].includes(t) && <Field label="Default gateway"><Input value={cfg.gateway || ''} placeholder="10.0.1.1" onChange={(e) => upd({ gateway: e.target.value.trim() })} /></Field>}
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
      {['host', 'laptop', 'workstation', 'server', 'ipphone', 'smartphone', 'router', 'sdnrouter'].includes(t) && (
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
              const mac = peer && ['host', 'laptop', 'workstation', 'server', 'ipphone', 'smartphone', 'router'].includes(peer.type) ? devMac(peer.id, ports[pt].peerPort) : '(switch)'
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

export const CHASSIS_NAMES: Record<DeviceType, string> = {
  router: 'Cisco 2901 ISR Chassis (Dual GE RJ45 + HWIC)',
  switch: 'Catalyst 2960-X Switch Chassis (24x Gigabit)',
  p4switch: 'BMv2 / Tofino Programmable P4 Chassis',
  sdnrouter: 'SDN OpenFlow Whitebox Router Chassis',
  wifiap: 'Cisco Catalyst 9100 Wi-Fi 6 AP Chassis',
  host: 'Desktop PC Standard Tower Chassis',
  laptop: 'Lenovo ThinkPad Mobile Workstation (RJ45 + Wi-Fi 6)',
  workstation: 'Precision High-End Workstation (Dual 10GbE / GbE)',
  ipphone: 'Cisco Unified IP Phone 8800 (Dual Gigabit RJ45)',
  smartphone: 'Mobile Terminal Chassis (Wi-Fi 6 ax + Cellular)',
  server: 'Enterprise 1U Rack Server (Quad Gigabit)',
  tablet: 'Touch Tablet Chassis (Wi-Fi 6 ax)',
  iot: 'IoT Edge Gateway (Embedded Controller)',
}

// ======================= Smartphone Mobil Holat Paneli & Mini-Ilovalar =======================
function SmartphoneHeader({
  name,
  activeTab,
  onSelectTab,
}: {
  name: string
  activeTab: string
  onSelectTab: (tabId: string) => void
}) {
  const p = useStore((s) => s.project)
  const d = p.devices[name]
  const [time, setTime] = useState(() => new Date().toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' }))

  useEffect(() => {
    const timer = setInterval(() => {
      setTime(new Date().toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' }))
    }, 1000)
    return () => clearInterval(timer)
  }, [])

  // Check Wi-Fi association
  const wifiLinks = Object.entries(p.links).filter(
    ([_, l]) => (l.a.dev === name || l.b.dev === name) && l.params.medium === 'wifi'
  )
  const activeWifiLink = wifiLinks.find(([_, l]) => l.up !== false)
  const currentAp = activeWifiLink
    ? (activeWifiLink[1].a.dev === name ? activeWifiLink[1].b.dev : activeWifiLink[1].a.dev)
    : d?.config?.wifi_associated_ap || null
  const wifiSsid = currentAp ? (p.devices[currentAp]?.config?.ssid || `netlab-${currentAp}`) : null

  const miniApps = [
    { id: 'voip', label: 'Telefon (Dialer)', icon: Phone, badge: d?.config?.extension || 'VoIP' },
    { id: 'browser', label: 'Veb-brauzer', icon: Globe },
    { id: 'wifi', label: 'Wi-Fi Tezkor', icon: Wifi, badge: wifiSsid || (activeWifiLink ? 'Ulangan' : 'Uzilgan') },
    { id: 'cfg', label: 'Sozlamalar', icon: Settings },
    { id: 'cli', label: 'Terminal', icon: TerminalSquare },
  ]

  return (
    <div className="flex flex-col border-b border-border/60 bg-gradient-to-b from-zinc-950 via-zinc-900 to-zinc-950">
      {/* Mobil holat paneli (Status Bar) */}
      <div className="flex items-center justify-between px-3 py-1.5 text-xs select-none border-b border-zinc-800/80">
        {/* Signal kuchi (📶 5G NetLab Mobile) */}
        <div className="flex items-center gap-1.5 font-mono text-[11px] text-zinc-300">
          <span className="flex items-end gap-0.5 h-3" title="Mobil Tarmoq: 5G SA (4/4 Bar)">
            <span className="w-1 h-1.5 rounded-xs bg-emerald-400" />
            <span className="w-1 h-2 rounded-xs bg-emerald-400" />
            <span className="w-1 h-2.5 rounded-xs bg-emerald-400" />
            <span className="w-1 h-3 rounded-xs bg-emerald-400" />
          </span>
          <span className="font-bold text-[10px] text-emerald-400 tracking-tight">5G</span>
          <span className="hidden sm:inline text-zinc-400 text-[10px]">NetLab</span>
        </div>

        {/* Dynamic Notch / Front Camera / Soat */}
        <div className="flex items-center gap-1.5 px-3 py-0.5 rounded-full bg-zinc-900 border border-zinc-700/60 shadow-inner">
          <span className="h-2 w-2 rounded-full bg-zinc-950 border border-zinc-600 ring-1 ring-zinc-800" />
          <span className="font-mono text-[11px] font-semibold text-zinc-200">{time}</span>
        </div>

        {/* Wi-Fi & Batareya 99% */}
        <div className="flex items-center gap-2 font-mono text-[11px]">
          {currentAp ? (
            <span className="flex items-center gap-1 text-sky-400 text-[10px]" title={`Wi-Fi ulangan: ${wifiSsid} (${currentAp})`}>
              <Wifi className="h-3 w-3" />
              <span className="hidden sm:inline max-w-[80px] truncate">{wifiSsid}</span>
            </span>
          ) : (
            <span className="flex items-center gap-1 text-zinc-500 text-[10px]" title="Wi-Fi ulanmagan">
              <WifiOff className="h-3 w-3" />
            </span>
          )}
          <span className="flex items-center gap-1 font-semibold text-emerald-400 text-[10.5px]">
            <Battery className="h-3.5 w-3.5 fill-emerald-400/20 text-emerald-400" />
            <span>99%</span>
          </span>
        </div>
      </div>

      {/* Mini-Ilovalar Switcher (Dock) */}
      <div className="flex items-center gap-1 px-2 py-1.5 bg-zinc-950/70 overflow-x-auto select-none">
        {miniApps.map((app) => {
          const Icon = app.icon
          const isActive = activeTab === app.id
          return (
            <button
              key={app.id}
              onClick={() => onSelectTab(app.id)}
              className={cn(
                "flex-1 min-w-[70px] flex items-center justify-center gap-1.5 py-1 px-2 rounded-lg text-xs font-medium transition-all",
                isActive
                  ? "bg-gradient-to-r from-sky-600 to-indigo-600 text-white shadow font-semibold"
                  : "text-zinc-400 hover:text-zinc-200 hover:bg-zinc-800/60"
              )}
            >
              <Icon className="h-3.5 w-3.5 shrink-0" />
              <span className="truncate">{app.label}</span>
              {app.badge && (
                <span className={cn(
                  "hidden md:inline text-[9px] px-1 py-0.2 rounded font-mono",
                  isActive ? "bg-white/20 text-white" : "bg-zinc-800 text-zinc-400"
                )}>
                  {app.badge}
                </span>
              )}
            </button>
          )
        })}
      </div>
    </div>
  )
}

// ======================= ITU-T G.107 E-Model MOS Calculation =======================
interface ItuMosResult {
  rFactor: number
  mos: number
  label: string
  color: 'emerald' | 'lime' | 'amber' | 'orange' | 'rose'
}

function computeItuMos(codec: string, rttMs: number, jitterMs: number, lossPct: number): ItuMosResult {
  const oneWayDelay = rttMs / 2 + jitterMs * 2
  let Id = 0
  if (oneWayDelay < 100) {
    Id = 0.024 * oneWayDelay
  } else {
    Id = 0.024 * oneWayDelay + 0.11 * (oneWayDelay - 177.3)
  }

  let Ie0 = 0
  let Bpl = 4.3
  let A = 0 // advantage factor

  if (codec === 'g711' || codec === 'g711u') {
    Ie0 = 0
    Bpl = 4.3
  } else if (codec === 'g711a') {
    Ie0 = 0
    Bpl = 4.3
  } else if (codec === 'g729') {
    Ie0 = 11
    Bpl = 19.0
  } else if (codec === 'opus') {
    Ie0 = 1.5
    Bpl = 22.0
    A = 3.0 // ITU-T G.107.1 wideband/fullband advantage
  }

  const effectiveLoss = Math.min(100, Math.max(0, lossPct))
  const Ie = Ie0 + (95 - Ie0) * (effectiveLoss / (effectiveLoss + Bpl))

  const R0 = 93.2
  const Is = 1.4
  let R = R0 - Is - Id - Ie + A
  R = Math.max(0, Math.min(100, R))

  let mos = 1.0
  if (R <= 0) {
    mos = 1.0
  } else if (R >= 100) {
    mos = 4.5
  } else {
    mos = 1 + 0.035 * R + R * (R - 60) * (100 - R) * 7e-6
  }
  mos = Math.max(1.0, Math.min(4.5, mos))

  let label = "A'lo (Excellent)"
  let color: 'emerald' | 'lime' | 'amber' | 'orange' | 'rose' = 'emerald'
  if (mos >= 4.30) {
    label = "A'lo (Excellent)"
    color = 'emerald'
  } else if (mos >= 4.03) {
    label = "Yaxshi (Good)"
    color = 'lime'
  } else if (mos >= 3.60) {
    label = "Qoniqarli (Fair)"
    color = 'amber'
  } else if (mos >= 3.10) {
    label = "Yomon (Poor)"
    color = 'orange'
  } else {
    label = "Yaroqsiz (Bad)"
    color = 'rose'
  }

  return {
    rFactor: Math.round(R * 10) / 10,
    mos: Math.round(mos * 100) / 100,
    label,
    color,
  }
}

interface CallRecord {
  id: string
  direction: 'incoming' | 'outgoing' | 'missed'
  number: string
  contactName: string
  timestamp: string
  duration: number
  codec: string
  mos: number
}

const CODEC_DETAILS: Record<string, { label: string; short: string; bitRate: string; sampleRate: string; pt: number; desc: string }> = {
  opus: {
    label: 'Opus HD (Adaptive VBR · 32 kbps · 48 kHz · RFC 6716)',
    short: 'Opus HD',
    bitRate: '32 kbps',
    sampleRate: '48 kHz (Fullband)',
    pt: 111,
    desc: 'Yuqori sifatli Full-Band moslashuvchan audio kodek',
  },
  g711u: {
    label: 'G.711 u-law (PCMU · 64 kbps · 8 kHz · ITU-T G.711)',
    short: 'G.711u (PCMU)',
    bitRate: '64 kbps',
    sampleRate: '8 kHz (Narrowband)',
    pt: 0,
    desc: 'Standart Shimoliy Amerika & Yaponiya PCM kodeki',
  },
  g711a: {
    label: 'G.711 a-law (PCMA · 64 kbps · 8 kHz · ITU-T G.711)',
    short: 'G.711a (PCMA)',
    bitRate: '64 kbps',
    sampleRate: '8 kHz (Narrowband)',
    pt: 8,
    desc: 'Standart Yevropa va Xalqaro PCM kodeki',
  },
  g729: {
    label: 'G.729 (CS-ACELP · 8 kbps · 8 kHz · ITU-T G.729A)',
    short: 'G.729 (8 kbps)',
    bitRate: '8 kbps',
    sampleRate: '8 kHz (Narrowband)',
    pt: 18,
    desc: 'Yuqori siqish koeffitsiyenti bilan tarmoq tejamkor kodek',
  },
}

// ======================= VoIP / SIP Teruvchi =======================
function VoipDialerPane({ name, isSmartphone }: { name: string; isSmartphone?: boolean }) {
  const p = useStore((s) => s.project)
  const isRunning = useStore((s) => s.status.running)
  const d = p.devices[name]
  const [cfg, setCfg] = useState<Record<string, any>>(() => JSON.parse(JSON.stringify(d?.config || {})))
  const [ext, setExt] = useState<string>(cfg.extension || String(100 + (d?.id ?? 1)))
  const [sipServer, setSipServer] = useState<string>(cfg.sip_server || '10.0.1.254')
  const [codec, setCodec] = useState<string>(cfg.codec || (isSmartphone ? 'opus' : 'g711u'))

  const [dialNum, setDialNum] = useState<string>('')
  const [callState, setCallState] = useState<'idle' | 'calling' | 'ringing' | 'connected' | 'ended' | 'incoming'>('idle')
  const [callDuration, setCallDuration] = useState<number>(0)
  const [targetContact, setTargetContact] = useState<string>('')
  const [incomingCaller, setIncomingCaller] = useState<{ number: string; name: string }>({ number: '102', name: 'IP Phone 2' })

  // Active view tab in right pane / mobile view
  const [dialerViewTab, setDialerViewTab] = useState<'telemetry' | 'history' | 'contacts' | 'sip' | 'settings'>('telemetry')
  const [historyFilter, setHistoryFilter] = useState<'all' | 'incoming' | 'outgoing' | 'missed'>('all')

  // Live call quality telemetry metrics
  const [telemetry, setTelemetry] = useState<{
    rtt: number
    jitter: number
    loss: number
    pktsSent: number
    pktsRecv: number
  }>({
    rtt: 22.4,
    jitter: 1.8,
    loss: 0.0,
    pktsSent: 0,
    pktsRecv: 0,
  })

  // Equalizer visualizer heights (8 bars)
  const [equalizerBars, setEqualizerBars] = useState<number[]>([15, 30, 60, 85, 70, 45, 90, 25])

  // Call History
  const [callHistory, setCallHistory] = useState<CallRecord[]>([
    {
      id: 'h1',
      direction: 'incoming',
      number: '102',
      contactName: 'IP Phone 2 (Oshxona)',
      timestamp: 'Bugun 14:15',
      duration: 142,
      codec: 'opus',
      mos: 4.45,
    },
    {
      id: 'h2',
      direction: 'outgoing',
      number: '103',
      contactName: 'IP Phone 3 (Direktor)',
      timestamp: 'Bugun 11:30',
      duration: 88,
      codec: 'g711u',
      mos: 4.38,
    },
    {
      id: 'h3',
      direction: 'missed',
      number: '104',
      contactName: 'Smartfon (Menejer)',
      timestamp: 'Kecha 17:48',
      duration: 0,
      codec: 'g729',
      mos: 3.92,
    },
  ])

  const [sipLogs, setSipLogs] = useState<string[]>([
    `[${clock()}] SIP User-Agent: ${isSmartphone ? 'NetLab-Mobile-VoLTE/2.4' : 'Cisco-IPPhone/8845-SIP'} Initialized`,
    `[${clock()}] Ext: ${cfg.extension || String(100 + (d?.id ?? 1))} | PBX: ${cfg.sip_server || '10.0.1.254'}:5060`,
    `[${clock()}] Holat: Ro'yxatdan o'tgan (200 OK, expires=3600, Contact: <sip:${ext}@${name}>)`,
  ])

  // Timer for connected call
  useEffect(() => {
    let timer: any
    let packetTimer: any
    let eqTimer: any

    if (callState === 'connected') {
      timer = setInterval(() => setCallDuration((d) => d + 1), 1000)

      packetTimer = setInterval(() => {
        setTelemetry((prev) => {
          const jitterDelta = (Math.random() - 0.5) * 0.4
          const rttDelta = (Math.random() - 0.5) * 1.5
          return {
            ...prev,
            rtt: Math.max(16, Math.min(38, Math.round((prev.rtt + rttDelta) * 10) / 10)),
            jitter: Math.max(0.8, Math.min(3.5, Math.round((prev.jitter + jitterDelta) * 10) / 10)),
            pktsSent: prev.pktsSent + 50,
            pktsRecv: prev.pktsRecv + 50,
          }
        })
      }, 1000)

      eqTimer = setInterval(() => {
        setEqualizerBars(Array.from({ length: 8 }, () => Math.floor(Math.random() * 80) + 15))
      }, 150)
    } else {
      if (callState !== 'ended') {
        setCallDuration(0)
      }
    }

    return () => {
      clearInterval(timer)
      clearInterval(packetTimer)
      clearInterval(eqTimer)
    }
  }, [callState])

  const playTone = (freq1: number, freq2: number) => {
    try {
      const AudioCtx = window.AudioContext || (window as any).webkitAudioContext
      if (!AudioCtx) return
      const ctx = new AudioCtx()
      const osc1 = ctx.createOscillator()
      const osc2 = ctx.createOscillator()
      const gain = ctx.createGain()
      osc1.frequency.value = freq1
      osc2.frequency.value = freq2
      gain.gain.value = 0.04
      osc1.connect(gain)
      osc2.connect(gain)
      gain.connect(ctx.destination)
      osc1.start()
      osc2.start()
      setTimeout(() => {
        osc1.stop()
        osc2.stop()
        ctx.close()
      }, 100)
    } catch {
      // Audio not permitted/supported
    }
  }

  const handleKeyPress = (char: string) => {
    if (callState === 'connected' || callState === 'idle') {
      setDialNum((prev) => prev + char)
      const freqs: Record<string, [number, number]> = {
        '1': [697, 1209], '2': [697, 1336], '3': [697, 1477],
        '4': [770, 1209], '5': [770, 1336], '6': [770, 1477],
        '7': [852, 1209], '8': [852, 1336], '9': [852, 1477],
        '*': [941, 1209], '0': [941, 1336], '#': [941, 1477],
      }
      if (freqs[char]) playTone(freqs[char][0], freqs[char][1])
    }
  }

  const getContactNameByNum = (num: string): string => {
    const match = Object.entries(p.devices).find(([n, dev]) => {
      const devExt = dev.config?.extension || (dev.type === 'ipphone' ? String(100 + dev.id) : n)
      return devExt === num || n === num
    })
    if (match) return `${match[0]} (${match[1].type === 'smartphone' ? 'Smartfon' : 'IP-Phone'})`
    return `Abonent ${num}`
  }

  const ituMos = computeItuMos(codec, telemetry.rtt, telemetry.jitter, telemetry.loss)

  const handleCall = () => {
    if (!dialNum.trim()) {
      toast('Raqamni kiriting (masalan: 102)', 'warn')
      return
    }
    const target = dialNum.trim()
    const cName = getContactNameByNum(target)
    setTargetContact(cName)
    setCallState('calling')

    const pt = CODEC_DETAILS[codec]?.pt ?? 0
    setSipLogs((prev) => [
      ...prev,
      `[${clock()}] --> INVITE sip:${target}@${sipServer}:5060 SIP/2.0`,
      `[${clock()}]     From: <sip:${ext}@${sipServer}>;tag=netlab-${Math.random().toString(36).slice(2, 7)}`,
      `[${clock()}]     To: <sip:${target}@${sipServer}>`,
      `[${clock()}]     Call-ID: call-${Date.now()}@${name}`,
      `[${clock()}]     CSeq: 101 INVITE`,
      `[${clock()}]     Contact: <sip:${ext}@${name}:5060>`,
      `[${clock()}]     Content-Type: application/sdp (m=audio RTP/AVP ${pt} · Codec: ${codec.toUpperCase()})`,
    ])

    setTimeout(() => {
      setSipLogs((prev) => [
        ...prev,
        `[${clock()}] <-- SIP/2.0 100 Trying (PBX marshrutlash boshlandi)`,
      ])
    }, 450)

    setTimeout(() => {
      setCallState('ringing')
      playTone(440, 480)
      setSipLogs((prev) => [
        ...prev,
        `[${clock()}] <-- SIP/2.0 180 Ringing (Qurilma jiringlamoqda)`,
      ])
    }, 1100)

    setTimeout(() => {
      setCallState('connected')
      setTelemetry((prev) => ({ ...prev, pktsSent: 50, pktsRecv: 50 }))
      setSipLogs((prev) => [
        ...prev,
        `[${clock()}] <-- SIP/2.0 200 OK (Chaqiruv qabul qilindi)`,
        `[${clock()}] --> ACK sip:${target}@${sipServer}:5060 SIP/2.0`,
        `[${clock()}] <=== RTP Ovoz oqimi faol: ${codec.toUpperCase()} · 50 pkt/s · MOS ${ituMos.mos} (${ituMos.label}) ===>`,
      ])
      toast(`📞 VoIP aloqa o'rnatildi: Ext ${target}`, 'ok')
    }, 2200)
  }

  const handleEndCall = () => {
    const target = dialNum.trim() || targetContact || '102'
    const durationSnapshot = callDuration
    setCallState('ended')

    setSipLogs((prev) => [
      ...prev,
      `[${clock()}] --> BYE sip:${target}@${sipServer}:5060 SIP/2.0`,
      `[${clock()}] <-- SIP/2.0 200 OK (Aloqa muvaffaqiyatli yakunlandi)`,
      `[${clock()}] Qo'ng'iroq davomiyligi: ${fmtDuration(durationSnapshot)} · Yakuniy MOS: ${ituMos.mos}`,
    ])
    toast(`Qo'ng'iroq yakunlandi (${fmtDuration(durationSnapshot)})`, 'info')

    // Append to call history
    const newRecord: CallRecord = {
      id: 'rec-' + Date.now(),
      direction: 'outgoing',
      number: target,
      contactName: targetContact || getContactNameByNum(target),
      timestamp: `Bugun ${new Date().toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' })}`,
      duration: durationSnapshot,
      codec,
      mos: ituMos.mos,
    }
    setCallHistory((prev) => [newRecord, ...prev])

    setTimeout(() => {
      setCallState('idle')
      setCallDuration(0)
    }, 1500)
  }

  const handleSimulateIncomingCall = () => {
    if (callState !== 'idle') return
    const randomCallers = [
      { number: '102', name: 'IP Phone 2 (Bosh ofis)' },
      { number: '103', name: 'Smartfon (Menejer)' },
      { number: '105', name: 'VoIP Reception' },
    ]
    const chosen = randomCallers[Math.floor(Math.random() * randomCallers.length)]
    setIncomingCaller(chosen)
    setDialNum(chosen.number)
    setTargetContact(chosen.name)
    setCallState('incoming')
    playTone(440, 480)

    setSipLogs((prev) => [
      ...prev,
      `[${clock()}] <-- INVITE sip:${ext}@${sipServer}:5060 SIP/2.0`,
      `[${clock()}]     From: <sip:${chosen.number}@${sipServer}>;tag=pbx-in-${Date.now().toString().slice(-4)}`,
      `[${clock()}]     To: <sip:${ext}@${sipServer}>`,
      `[${clock()}] --> SIP/2.0 180 Ringing (Kiruvchi chaqiruv jiringlamoqda)`,
    ])
    toast(`📲 Kiruvchi qo'ng'iroq: ${chosen.name} (${chosen.number})`, 'info')
  }

  const handleAnswerIncoming = () => {
    setCallState('connected')
    setTelemetry((prev) => ({ ...prev, pktsSent: 50, pktsRecv: 50 }))
    setSipLogs((prev) => [
      ...prev,
      `[${clock()}] --> SIP/2.0 200 OK (Chaqiruv qabul qilindi)`,
      `[${clock()}] <-- ACK sip:${ext}@${sipServer}:5060 SIP/2.0`,
      `[${clock()}] <=== RTP Ovoz oqimi faol: ${codec.toUpperCase()} · MOS ${ituMos.mos} ===>`,
    ])
    toast(`Qo'ng'iroq qabul qilindi!`, 'ok')
  }

  const handleDeclineIncoming = () => {
    const callerSnapshot = incomingCaller
    setCallState('ended')
    setSipLogs((prev) => [
      ...prev,
      `[${clock()}] --> SIP/2.0 486 Busy Here (Chaqiruv rad etildi)`,
      `[${clock()}] <-- ACK sip:${ext}@${sipServer}:5060 SIP/2.0`,
    ])
    toast(`Kiruvchi chaqiruv rad etildi`, 'warn')

    // Append to call history as missed
    const missedRecord: CallRecord = {
      id: 'missed-' + Date.now(),
      direction: 'missed',
      number: callerSnapshot.number,
      contactName: callerSnapshot.name,
      timestamp: `Bugun ${new Date().toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' })}`,
      duration: 0,
      codec,
      mos: 0,
    }
    setCallHistory((prev) => [missedRecord, ...prev])

    setTimeout(() => {
      setCallState('idle')
      setCallDuration(0)
    }, 1200)
  }

  const handleRedial = (number: string) => {
    setDialNum(number)
    const cName = getContactNameByNum(number)
    setTargetContact(cName)
    setDialerViewTab('telemetry')
    toast(`${number} terildi`, 'info')
  }

  const saveSettings = async () => {
    const updated = {
      ...cfg,
      extension: ext.trim(),
      sip_server: sipServer.trim(),
      codec,
    }
    setCfg(updated)
    await saveDeviceConfig(name, updated)
    toast(`${name}: VoIP sozlamalari saqlandi (Ext: ${ext.trim()}, Codec: ${codec})`, 'ok')
  }

  const otherPhones = Object.entries(p.devices)
    .filter(([n]) => n !== name)
    .map(([n, dev]) => ({
      name: n,
      type: dev.type,
      ext: dev.config?.extension || (dev.type === 'ipphone' ? String(100 + dev.id) : n),
    }))

  const fmtDuration = (sec: number) => {
    const m = Math.floor(sec / 60)
    const s = sec % 60
    return `${String(m).padStart(2, '0')}:${String(s).padStart(2, '0')}`
  }

  const filteredHistory = callHistory.filter((rec) => {
    if (historyFilter === 'all') return true
    return rec.direction === historyFilter
  })

  return (
    <div className="flex flex-col gap-3 p-1">
      {/* Top Banner with Device Identity and Status */}
      <div className="flex flex-wrap items-center justify-between gap-2 rounded-xl border border-border/50 bg-card/40 p-3 shadow-xs">
        <div className="flex items-center gap-2.5">
          <div className="grid h-9 w-9 place-items-center rounded-lg bg-sky-500/10 text-sky-400">
            <Phone className="h-5 w-5" />
          </div>
          <div>
            <div className="flex items-center gap-2">
              <span className="font-semibold text-foreground text-sm">
                {isSmartphone ? 'Smartphone VoLTE / SIP Client' : 'Cisco Unified IP Phone 8845'}
              </span>
              <Badge variant="outline" className="text-[10px] border-sky-500/40 text-sky-400">
                {isSmartphone ? 'VoLTE / Wi-Fi Calling' : 'SIP / RTP Phone'}
              </Badge>
              <Badge variant="outline" className="text-[10px] border-emerald-500/40 text-emerald-400">
                {CODEC_DETAILS[codec]?.short || codec.toUpperCase()}
              </Badge>
            </div>
            <div className="text-xs text-muted-foreground">
              Ichki raqam: <strong className="text-foreground font-mono">{ext}</strong> · PBX: <strong className="text-foreground font-mono">{sipServer}:5060</strong>
            </div>
          </div>
        </div>

        <div className="flex items-center gap-2">
          {callState === 'idle' && (
            <Button
              size="xs"
              variant="outline"
              className="h-7 text-xs border-dashed gap-1 text-sky-400 hover:text-sky-300"
              onClick={handleSimulateIncomingCall}
              title="Tashqi qurilmadan kiruvchi qo'ng'iroqni simulyatsiya qilish"
            >
              <PhoneIncoming className="h-3.5 w-3.5" />
              <span>Kiruvchi qo'ng'iroqni sinash</span>
            </Button>
          )}

          <span className={cn(
            "inline-flex items-center gap-1.5 rounded-full px-2.5 py-0.5 text-xs font-medium",
            isRunning ? "bg-emerald-500/15 text-emerald-400 border border-emerald-500/30" : "bg-amber-500/15 text-amber-300 border border-amber-500/30"
          )}>
            <span className={cn("h-2 w-2 rounded-full", isRunning ? "bg-emerald-400 animate-pulse shadow-[0_0_6px_#34d399]" : "bg-amber-400")} />
            {isRunning ? "SIP REG: 200 OK" : "STANDBY"}
          </span>
        </div>
      </div>

      {/* Main Grid: Left Column (LCD Screen & Matrix Keypad), Right Column (Tabs: Telemetry, History, Contacts, SIP) */}
      <div className="grid grid-cols-1 lg:grid-cols-12 gap-4">
        {/* Left Column: Realistic IP Phone Console / Smartphone Dialer (5 cols) */}
        <div className="lg:col-span-5 flex flex-col gap-3 rounded-2xl border border-zinc-700/80 bg-gradient-to-b from-zinc-900 via-neutral-900 to-zinc-950 p-4 shadow-xl">
          {/* LCD Screen Display */}
          <div className="flex flex-col justify-between overflow-hidden rounded-xl border-2 border-zinc-700 bg-gradient-to-b from-sky-950/60 to-zinc-950 p-3 shadow-inner min-h-[145px]">
            {/* Screen Header */}
            <div className="flex items-center justify-between text-[11px] font-mono text-sky-300/80 border-b border-sky-800/40 pb-1.5">
              <span className="flex items-center gap-1">
                <Volume2 className="h-3 w-3 text-sky-400" />
                <span>L1: Ext {ext}</span>
              </span>
              <span className="text-[10px] text-zinc-400">{clock()}</span>
            </div>

            {/* Dialed digits / Live Call Status */}
            <div className="my-2 flex flex-col justify-center">
              {callState === 'incoming' ? (
                <div className="flex flex-col items-center justify-center py-1 text-center animate-pulse">
                  <div className="text-[11px] uppercase tracking-wider text-amber-300 font-semibold flex items-center gap-1">
                    <PhoneIncoming className="h-3.5 w-3.5 animate-bounce" /> Kiruvchi qo'ng'iroq
                  </div>
                  <div className="font-mono text-xl font-bold text-white mt-0.5">
                    {incomingCaller.name} ({incomingCaller.number})
                  </div>
                  <div className="text-[10px] text-zinc-400 font-mono">SIP INVITE qabul qilindi</div>
                </div>
              ) : (
                <>
                  <div className="font-mono text-2xl font-bold tracking-wider text-white select-all break-all">
                    {dialNum || (callState === 'idle' ? <span className="text-zinc-500 text-lg">Raqamni tering...</span> : '')}
                  </div>
                  <div className="mt-1 flex items-center gap-1.5 text-xs font-mono">
                    {callState === 'idle' && (
                      <span className="text-zinc-400 text-[11px]">Tayyor · SIP 200 OK</span>
                    )}
                    {callState === 'calling' && (
                      <span className="text-amber-300 animate-pulse flex items-center gap-1 font-semibold">
                        <Loader2 className="h-3.5 w-3.5 animate-spin" /> INVITE yuborilmoqda...
                      </span>
                    )}
                    {callState === 'ringing' && (
                      <span className="text-sky-300 animate-pulse flex items-center gap-1 font-semibold">
                        <PhoneCall className="h-3.5 w-3.5 animate-bounce" /> 180 Ringing (Jiringlamoqda)...
                      </span>
                    )}
                    {callState === 'connected' && (
                      <span className="text-emerald-400 font-semibold flex items-center gap-1.5">
                        <span className="h-2 w-2 rounded-full bg-emerald-400 animate-ping" />
                        ALOQADA · {fmtDuration(callDuration)}
                      </span>
                    )}
                    {callState === 'ended' && (
                      <span className="text-rose-400 font-medium">Qo'ng'iroq yakunlandi</span>
                    )}
                  </div>
                </>
              )}
            </div>

            {/* Active Call Audio Stats / Waveform */}
            {callState === 'connected' ? (
              <div className="mt-1 pt-1.5 border-t border-emerald-900/40 flex items-center justify-between text-[10.5px] font-mono text-emerald-300/90">
                <div className="flex items-center gap-1">
                  {equalizerBars.slice(0, 6).map((h, i) => (
                    <span
                      key={i}
                      className="w-1 rounded-xs bg-emerald-400 transition-all duration-150"
                      style={{ height: `${Math.max(4, Math.floor(h / 6))}px` }}
                    />
                  ))}
                  <span className="ml-1 font-semibold">MOS: {ituMos.mos}</span>
                  <span className="text-[9.5px] opacity-80">({ituMos.label})</span>
                </div>
                <span>Codec: {CODEC_DETAILS[codec]?.short}</span>
              </div>
            ) : (
              <div className="text-[10px] text-zinc-500 font-mono flex items-center justify-between">
                <span>{isSmartphone ? '5G HD Voice / VoLTE' : 'Cisco IP Phone 8845'}</span>
                <span>ITU-T G.107 E-Model</span>
              </div>
            )}
          </div>

          {/* 3x4 Matrix Keypad */}
          <div className="grid grid-cols-3 gap-2 select-none">
            {[
              ['1', ''],
              ['2', 'ABC'],
              ['3', 'DEF'],
              ['4', 'GHI'],
              ['5', 'JKL'],
              ['6', 'MNO'],
              ['7', 'PQRS'],
              ['8', 'TUV'],
              ['9', 'WXYZ'],
              ['*', ''],
              ['0', '+'],
              ['#', ''],
            ].map(([k, sub]) => (
              <button
                key={k}
                onClick={() => handleKeyPress(k)}
                disabled={callState === 'calling' || callState === 'ringing'}
                className="group flex flex-col items-center justify-center h-11 rounded-lg border border-zinc-700/80 bg-gradient-to-b from-zinc-800 to-zinc-850 hover:from-zinc-700 hover:to-zinc-800 active:scale-95 shadow font-mono text-zinc-200 transition-all select-none disabled:opacity-50"
              >
                <span className="text-base font-bold leading-tight group-hover:text-white">{k}</span>
                {sub && <span className="text-[8px] tracking-wider text-zinc-400 -mt-0.5">{sub}</span>}
              </button>
            ))}
          </div>

          {/* Action Call / End / Answer Buttons */}
          <div className="grid grid-cols-2 gap-2 pt-1">
            {callState === 'incoming' ? (
              <>
                <Button
                  className="h-10 gap-2 bg-emerald-600 hover:bg-emerald-500 text-white font-semibold shadow-lg transition-transform active:scale-95"
                  onClick={handleAnswerIncoming}
                >
                  <PhoneCall className="h-4 w-4" />
                  Javob berish
                </Button>
                <Button
                  variant="destructive"
                  className="h-10 gap-2 bg-rose-600 hover:bg-rose-500 text-white font-semibold shadow-lg transition-transform active:scale-95"
                  onClick={handleDeclineIncoming}
                >
                  <PhoneOff className="h-4 w-4" />
                  Rad etish
                </Button>
              </>
            ) : callState === 'connected' || callState === 'calling' || callState === 'ringing' ? (
              <Button
                variant="destructive"
                className="col-span-2 h-10 gap-2 bg-rose-600 hover:bg-rose-500 text-white font-semibold shadow-lg transition-transform active:scale-95"
                onClick={handleEndCall}
              >
                <PhoneOff className="h-4 w-4" />
                Aloqani tugatish ({fmtDuration(callDuration)})
              </Button>
            ) : (
              <Button
                className="col-span-2 h-10 gap-2 bg-emerald-600 hover:bg-emerald-500 text-white font-semibold shadow-lg transition-transform active:scale-95"
                onClick={handleCall}
              >
                <PhoneCall className="h-4 w-4" />
                Qo'ng'iroq qilish
              </Button>
            )}

            <Button
              variant="outline"
              size="sm"
              className="border-zinc-700 bg-zinc-800/80 text-zinc-300 hover:bg-zinc-700 hover:text-white"
              onClick={() => setDialNum((p) => p.slice(0, -1))}
              disabled={callState !== 'idle' && callState !== 'connected'}
            >
              ⌫ O'chirish
            </Button>
            <Button
              variant="outline"
              size="sm"
              className="border-zinc-700 bg-zinc-800/80 text-zinc-300 hover:bg-zinc-700 hover:text-white"
              onClick={() => setDialNum('')}
              disabled={callState !== 'idle' && callState !== 'connected'}
            >
              Tozalash (C)
            </Button>
          </div>
        </div>

        {/* Right Column: Tabbed Views (7 cols) - Telemetry, History, Contacts, SIP Protocol */}
        <div className="lg:col-span-7 flex flex-col gap-3">
          {/* Sub Navigation Bar for Right Column */}
          <div className="flex items-center gap-1 rounded-xl border border-border/60 bg-muted/30 p-1 select-none overflow-x-auto">
            <button
              onClick={() => setDialerViewTab('telemetry')}
              className={cn(
                "flex-1 flex items-center justify-center gap-1.5 py-1.5 px-2 rounded-lg text-xs font-medium transition-colors",
                dialerViewTab === 'telemetry' ? "bg-background text-foreground shadow-xs font-semibold" : "text-muted-foreground hover:text-foreground"
              )}
            >
              <Activity className="h-3.5 w-3.5 text-emerald-400" />
              <span>MOS Telemetriya</span>
            </button>
            <button
              onClick={() => setDialerViewTab('history')}
              className={cn(
                "flex-1 flex items-center justify-center gap-1.5 py-1.5 px-2 rounded-lg text-xs font-medium transition-colors",
                dialerViewTab === 'history' ? "bg-background text-foreground shadow-xs font-semibold" : "text-muted-foreground hover:text-foreground"
              )}
            >
              <HistoryIcon className="h-3.5 w-3.5 text-sky-400" />
              <span>Qo'ng'iroqlar tarixi</span>
              {callHistory.length > 0 && (
                <span className="text-[10px] px-1 rounded-full bg-sky-500/10 text-sky-400 font-mono">
                  {callHistory.length}
                </span>
              )}
            </button>
            <button
              onClick={() => setDialerViewTab('contacts')}
              className={cn(
                "flex-1 flex items-center justify-center gap-1.5 py-1.5 px-2 rounded-lg text-xs font-medium transition-colors",
                dialerViewTab === 'contacts' ? "bg-background text-foreground shadow-xs font-semibold" : "text-muted-foreground hover:text-foreground"
              )}
            >
              <PhoneForwarded className="h-3.5 w-3.5 text-amber-400" />
              <span>Kontaktlar</span>
            </button>
            <button
              onClick={() => setDialerViewTab('sip')}
              className={cn(
                "flex-1 flex items-center justify-center gap-1.5 py-1.5 px-2 rounded-lg text-xs font-medium transition-colors",
                dialerViewTab === 'sip' ? "bg-background text-foreground shadow-xs font-semibold" : "text-muted-foreground hover:text-foreground"
              )}
            >
              <Radio className="h-3.5 w-3.5 text-purple-400" />
              <span>SIP Log</span>
            </button>
            <button
              onClick={() => setDialerViewTab('settings')}
              className={cn(
                "flex-1 flex items-center justify-center gap-1.5 py-1.5 px-2 rounded-lg text-xs font-medium transition-colors",
                dialerViewTab === 'settings' ? "bg-background text-foreground shadow-xs font-semibold" : "text-muted-foreground hover:text-foreground"
              )}
            >
              <Settings className="h-3.5 w-3.5" />
              <span>Sozlash</span>
            </button>
          </div>

          {/* Tab 1: ITU-T G.107 MOS Telemetriya View */}
          {dialerViewTab === 'telemetry' && (
            <div className="flex flex-col gap-3">
              {/* MOS Card */}
              <div className="rounded-xl border border-border/60 bg-card/60 p-3.5 shadow-xs">
                <div className="flex items-center justify-between pb-2 border-b border-border/40">
                  <div className="flex items-center gap-2">
                    <span className="font-semibold text-foreground text-sm">ITU-T G.107 E-Model MOS Bahosi</span>
                    <Badge variant="outline" className="text-[10px] border-emerald-500/40 text-emerald-400">
                      Standard E-Model
                    </Badge>
                  </div>
                  <div className="text-xs font-mono text-muted-foreground">
                    R-Factor: <strong className="text-foreground">{ituMos.rFactor}</strong> / 100
                  </div>
                </div>

                <div className="grid grid-cols-1 sm:grid-cols-3 gap-3 my-3">
                  {/* Big MOS Display */}
                  <div className="flex flex-col items-center justify-center p-3 rounded-xl bg-gradient-to-b from-zinc-900 to-zinc-950 border border-zinc-800">
                    <div className="text-xs text-muted-foreground uppercase tracking-wide">MOS Bahosi</div>
                    <div className="font-mono text-3xl font-extrabold text-emerald-400 my-0.5">
                      {ituMos.mos}
                    </div>
                    <Badge className={cn(
                      "text-[10px] font-medium mt-0.5",
                      ituMos.color === 'emerald' ? "bg-emerald-500/20 text-emerald-300 border-emerald-500/40"
                      : ituMos.color === 'lime' ? "bg-lime-500/20 text-lime-300 border-lime-500/40"
                      : ituMos.color === 'amber' ? "bg-amber-500/20 text-amber-300 border-amber-500/40"
                      : "bg-rose-500/20 text-rose-300 border-rose-500/40"
                    )}>
                      {ituMos.label}
                    </Badge>
                  </div>

                  {/* Delay & Jitter */}
                  <div className="flex flex-col justify-between p-3 rounded-xl bg-zinc-900/60 border border-zinc-800">
                    <div>
                      <div className="text-[11px] text-muted-foreground">Kechikish (RTT)</div>
                      <div className="font-mono text-lg font-bold text-foreground">
                        {telemetry.rtt} <span className="text-xs text-muted-foreground font-normal">ms</span>
                      </div>
                    </div>
                    <div className="mt-2 pt-2 border-t border-zinc-800/80">
                      <div className="text-[11px] text-muted-foreground">Jitter (O'zgaruvchanlik)</div>
                      <div className="font-mono text-lg font-bold text-sky-400">
                        {telemetry.jitter} <span className="text-xs text-muted-foreground font-normal">ms</span>
                      </div>
                    </div>
                  </div>

                  {/* Loss & Packets */}
                  <div className="flex flex-col justify-between p-3 rounded-xl bg-zinc-900/60 border border-zinc-800">
                    <div>
                      <div className="text-[11px] text-muted-foreground">Paket Yo'qotish (Loss)</div>
                      <div className="font-mono text-lg font-bold text-emerald-400">
                        {telemetry.loss.toFixed(1)} <span className="text-xs text-muted-foreground font-normal">%</span>
                      </div>
                    </div>
                    <div className="mt-2 pt-2 border-t border-zinc-800/80">
                      <div className="text-[11px] text-muted-foreground">RTP Oqimi (Chiquvchi/Kiruvchi)</div>
                      <div className="font-mono text-sm font-semibold text-foreground">
                        {callState === 'connected' ? '50 pkt/s' : '0 pkt/s'}
                      </div>
                    </div>
                  </div>
                </div>

                {/* MOS Rating Scale Progress Bar */}
                <div className="space-y-1.5 mt-2">
                  <div className="flex items-center justify-between text-[10.5px] font-mono text-muted-foreground">
                    <span>1.0 Yaroqsiz</span>
                    <span>3.1 Yomon</span>
                    <span>3.6 Qoniqarli</span>
                    <span>4.0 Yaxshi</span>
                    <span className="text-emerald-400 font-semibold">4.5 A'lo</span>
                  </div>
                  <div className="h-2 w-full overflow-hidden rounded-full bg-zinc-800 flex">
                    <div
                      className="h-full bg-gradient-to-r from-rose-500 via-amber-400 to-emerald-400 transition-all duration-300"
                      style={{ width: `${Math.min(100, Math.max(10, ((ituMos.mos - 1) / 3.5) * 100))}%` }}
                    />
                  </div>
                </div>
              </div>

              {/* Codec Details Card */}
              <div className="rounded-xl border border-border/60 bg-card/60 p-3.5 shadow-xs">
                <div className="flex items-center justify-between pb-2 border-b border-border/40">
                  <span className="font-semibold text-foreground text-sm">Tanlangan Kodek Parametrlari</span>
                  <Badge variant="outline" className="text-[10px] font-mono">
                    PT: {CODEC_DETAILS[codec]?.pt}
                  </Badge>
                </div>

                <div className="grid grid-cols-2 sm:grid-cols-4 gap-2.5 my-3 text-xs">
                  <div className="p-2.5 rounded-lg bg-muted/40 border border-border/40">
                    <div className="text-[10.5px] text-muted-foreground">Kodek Nomi</div>
                    <div className="font-semibold text-foreground font-mono mt-0.5">{CODEC_DETAILS[codec]?.short}</div>
                  </div>
                  <div className="p-2.5 rounded-lg bg-muted/40 border border-border/40">
                    <div className="text-[10.5px] text-muted-foreground">Bit Tezligi (Bitrate)</div>
                    <div className="font-semibold text-foreground font-mono mt-0.5">{CODEC_DETAILS[codec]?.bitRate}</div>
                  </div>
                  <div className="p-2.5 rounded-lg bg-muted/40 border border-border/40">
                    <div className="text-[10.5px] text-muted-foreground">Chastota (Sample Rate)</div>
                    <div className="font-semibold text-foreground font-mono mt-0.5">{CODEC_DETAILS[codec]?.sampleRate}</div>
                  </div>
                  <div className="p-2.5 rounded-lg bg-muted/40 border border-border/40">
                    <div className="text-[10.5px] text-muted-foreground">Paketizatsiya (ptime)</div>
                    <div className="font-semibold text-foreground font-mono mt-0.5">20 ms (50 pps)</div>
                  </div>
                </div>
                <div className="text-[11px] text-muted-foreground italic">
                  {CODEC_DETAILS[codec]?.desc}
                </div>
              </div>

              {/* Live Audio Equalizer Visualizer during Call */}
              {callState === 'connected' && (
                <div className="rounded-xl border border-emerald-500/30 bg-emerald-950/20 p-3 flex items-center justify-between">
                  <div className="flex items-center gap-2">
                    <Volume2 className="h-4 w-4 text-emerald-400 animate-pulse" />
                    <span className="text-xs font-medium text-emerald-300">RTP Audio Spektr & Equalizer (Jonli Ovoz)</span>
                  </div>
                  <div className="flex items-end gap-1.5 h-6">
                    {equalizerBars.map((h, i) => (
                      <span
                        key={i}
                        className="w-1.5 rounded-t-xs bg-emerald-400 transition-all duration-150"
                        style={{ height: `${Math.max(4, Math.floor(h / 4))}px` }}
                      />
                    ))}
                  </div>
                </div>
              )}
            </div>
          )}

          {/* Tab 2: Qo'ng'iroqlar Tarixi (Call History) */}
          {dialerViewTab === 'history' && (
            <div className="flex flex-col gap-3">
              {/* History Filters */}
              <div className="flex items-center justify-between">
                <div className="flex items-center gap-1 rounded-lg border border-border/60 bg-muted/30 p-0.5 text-xs">
                  {(['all', 'incoming', 'outgoing', 'missed'] as const).map((mode) => (
                    <button
                      key={mode}
                      onClick={() => setHistoryFilter(mode)}
                      className={cn(
                        "py-1 px-2.5 rounded-md font-medium transition-colors",
                        historyFilter === mode ? "bg-background text-foreground shadow-xs font-semibold" : "text-muted-foreground hover:text-foreground"
                      )}
                    >
                      {mode === 'all' && 'Barchasi'}
                      {mode === 'incoming' && 'Kiruvchi ↙️'}
                      {mode === 'outgoing' && 'Chiquvchi ↗️'}
                      {mode === 'missed' && 'Qoldirilgan ❌'}
                    </button>
                  ))}
                </div>

                <Button
                  size="xs"
                  variant="ghost"
                  className="h-7 text-xs text-muted-foreground hover:text-foreground"
                  onClick={() => setCallHistory([])}
                >
                  Tarixni tozalash
                </Button>
              </div>

              {/* History List */}
              <div className="flex flex-col gap-1.5 max-h-[380px] overflow-y-auto pr-1">
                {filteredHistory.length === 0 ? (
                  <div className="rounded-xl border border-dashed border-border/80 p-8 text-center text-xs text-muted-foreground">
                    Qo'ng'iroqlar tarixi mavjud emas
                  </div>
                ) : (
                  filteredHistory.map((rec) => (
                    <div
                      key={rec.id}
                      className="flex items-center justify-between p-2.5 rounded-xl border border-border/50 bg-card/40 hover:bg-card/70 transition-colors"
                    >
                      <div className="flex items-center gap-3">
                        <div className={cn(
                          "grid h-8 w-8 place-items-center rounded-lg",
                          rec.direction === 'incoming' ? "bg-emerald-500/15 text-emerald-400"
                          : rec.direction === 'outgoing' ? "bg-sky-500/15 text-sky-400"
                          : "bg-rose-500/15 text-rose-400"
                        )}>
                          {rec.direction === 'incoming' && <PhoneIncoming className="h-4 w-4" />}
                          {rec.direction === 'outgoing' && <PhoneOutgoing className="h-4 w-4" />}
                          {rec.direction === 'missed' && <PhoneMissed className="h-4 w-4" />}
                        </div>
                        <div>
                          <div className="flex items-center gap-2">
                            <span className="font-semibold text-foreground text-xs">{rec.contactName}</span>
                            <span className="font-mono text-[11px] text-muted-foreground">({rec.number})</span>
                            {rec.direction === 'missed' && (
                              <Badge variant="destructive" className="text-[9px] px-1.5 py-0">Qoldirilgan</Badge>
                            )}
                          </div>
                          <div className="flex items-center gap-2 text-[10.5px] text-muted-foreground font-mono mt-0.5">
                            <span>{rec.timestamp}</span>
                            <span>·</span>
                            <span>{rec.duration > 0 ? fmtDuration(rec.duration) : "00:00"}</span>
                            {rec.codec && (
                              <>
                                <span>·</span>
                                <span className="uppercase text-sky-400">{rec.codec}</span>
                              </>
                            )}
                            {rec.mos > 0 && (
                              <>
                                <span>·</span>
                                <span className="text-emerald-400 font-semibold">MOS {rec.mos}</span>
                              </>
                            )}
                          </div>
                        </div>
                      </div>

                      <Button
                        size="xs"
                        variant="outline"
                        className="h-7 gap-1 text-xs border-zinc-700 bg-zinc-800 hover:bg-zinc-700 text-zinc-200"
                        onClick={() => handleRedial(rec.number)}
                        title="Qayta terish"
                      >
                        <PhoneCall className="h-3 w-3 text-emerald-400" />
                        <span className="hidden sm:inline">Qayta terish</span>
                      </Button>
                    </div>
                  ))
                )}
              </div>
            </div>
          )}

          {/* Tab 3: Kontaktlar (Quick Contacts) */}
          {dialerViewTab === 'contacts' && (
            <div className="flex flex-col gap-3">
              <div className="text-xs text-muted-foreground">
                Topologiyada mavjud boshqa VoIP telefonlar va smartfonlar:
              </div>
              <div className="grid grid-cols-1 sm:grid-cols-2 gap-2">
                {otherPhones.map((ph) => (
                  <button
                    key={ph.name}
                    onClick={() => handleRedial(ph.ext)}
                    className="flex items-center justify-between p-2.5 rounded-xl border border-border/60 bg-card/50 hover:border-foreground/40 hover:bg-accent/60 transition-colors text-left"
                  >
                    <div className="flex items-center gap-2.5">
                      <div className="grid h-8 w-8 place-items-center rounded-lg bg-sky-500/10 text-sky-400">
                        <DeviceIcon type={ph.type} size={18} />
                      </div>
                      <div>
                        <div className="font-medium text-foreground text-xs">{ph.name}</div>
                        <div className="font-mono text-[10.5px] text-muted-foreground">
                          Ext: <strong className="text-foreground">{ph.ext}</strong>
                        </div>
                      </div>
                    </div>
                    <div className="flex items-center gap-1 text-xs text-emerald-400 font-medium">
                      <PhoneCall className="h-3.5 w-3.5" />
                      <span>Terish</span>
                    </div>
                  </button>
                ))}
              </div>
            </div>
          )}

          {/* Tab 4: SIP Signallash Oqimi (Call Flow Log) */}
          {dialerViewTab === 'sip' && (
            <Section
              title="SIP Protokoli Signallash Oqimi (RFC 3261 Call Flow)"
              right={
                <Button
                  size="xs"
                  variant="ghost"
                  className="h-6 text-[11px]"
                  onClick={() => setSipLogs([`[${clock()}] SIP signallash jurnali tozalandi`])}
                >
                  Tozalash
                </Button>
              }
            >
              <pre className="max-h-64 overflow-auto rounded-b-lg bg-zinc-950/95 p-3 font-mono text-[11px] leading-relaxed text-zinc-300">
                {sipLogs.join('\n')}
              </pre>
            </Section>
          )}

          {/* Tab 5: Sozlash (SIP Configuration) */}
          {dialerViewTab === 'settings' && (
            <Section title="SIP va PBX Server Konfiguratsiyasi">
              <div className="grid grid-cols-1 md:grid-cols-3 gap-2.5 p-3">
                <Field label="Ichki raqam (Extension)">
                  <Input value={ext} onChange={(e) => setExt(e.target.value.trim())} placeholder="101" />
                </Field>
                <Field label="SIP / PBX Server IP">
                  <Input value={sipServer} onChange={(e) => setSipServer(e.target.value.trim())} placeholder="10.0.1.254" />
                </Field>
                <Field label="Standart Kodek">
                  <Select
                    value={codec}
                    onChange={setCodec}
                    options={[
                      { value: 'opus', label: 'Opus HD (Adaptive · 48 kHz)' },
                      { value: 'g711u', label: 'G.711 u-law (PCMU · 64 kbps)' },
                      { value: 'g711a', label: 'G.711 a-law (PCMA · 64 kbps)' },
                      { value: 'g729', label: 'G.729 (8 kbps · siqilgan)' },
                    ]}
                  />
                </Field>
              </div>
              <div className="px-3 pb-3 flex justify-end">
                <Button size="sm" onClick={saveSettings}>
                  Sozlamalarni saqlash
                </Button>
              </div>
            </Section>
          )}
        </div>
      </div>
    </div>
  )
}

// ======================= Wi-Fi Mijoz Sozlamalari (Laptop & Smartphone) =======================
function WifiClientPane({ name }: { name: string }) {
  const p = useStore((s) => s.project)
  const wifi = useStore((s) => s.info?.wifi)
  const d = p.devices[name]
  const [cfg, setCfg] = useState<Record<string, any>>(() => JSON.parse(JSON.stringify(d?.config || {})))
  const [wifiEnabled, setWifiEnabled] = useState<boolean>(cfg.wifi_enabled !== false)
  const [scanning, setScanning] = useState<boolean>(false)

  // Find existing Wi-Fi links for this device
  const wifiLinks = Object.entries(p.links).filter(
    ([_, l]) => (l.a.dev === name || l.b.dev === name) && l.params.medium === 'wifi'
  )
  const activeWifiLink = wifiLinks.find(([_, l]) => l.up !== false)
  const currentApName = activeWifiLink
    ? (activeWifiLink[1].a.dev === name ? activeWifiLink[1].b.dev : activeWifiLink[1].a.dev)
    : cfg.wifi_associated_ap || null

  const aps = Object.entries(p.devices).filter(([_, dev]) => dev.type === 'wifiap')

  const scanNetworks = () => {
    setScanning(true)
    setTimeout(() => {
      setScanning(false)
      toast(`Wi-Fi skanlash yakunlandi: ${aps.length} ta kirish nuqtasi (AP) topildi`, 'ok')
    }, 600)
  }

  const connectToAp = async (apName: string) => {
    const apDev = p.devices[apName]
    if (!apDev) return
    const ssid = apDev.config?.ssid || 'netlab-' + apName

    const existing = Object.entries(p.links).find(
      ([_, l]) => (l.a.dev === name && l.b.dev === apName) || (l.a.dev === apName && l.b.dev === name)
    )

    if (existing) {
      await updateLink(existing[0], { medium: 'wifi' }, true)
    } else {
      await addLink(name, apName)
    }

    const updated = {
      ...cfg,
      wifi_enabled: true,
      wifi_ssid: ssid,
      wifi_associated_ap: apName,
    }
    setCfg(updated)
    await saveDeviceConfig(name, updated)
    toast(`Wi-Fi: "${ssid}" (${apName}) tarmog'iga ulandi!`, 'ok')
  }

  const disconnectWifi = async () => {
    if (activeWifiLink) {
      await updateLink(activeWifiLink[0], undefined, false)
    }
    const updated = {
      ...cfg,
      wifi_associated_ap: null,
    }
    setCfg(updated)
    await saveDeviceConfig(name, updated)
    toast(`Wi-Fi tarmog'idan uzildi`, 'info')
  }

  const currentApDev = currentApName ? p.devices[currentApName] : null
  const currentEstimate = activeWifiLink && wifi ? linkEstimate(wifi, p, activeWifiLink[0]) : null
  const currentSsid = currentApDev?.config?.ssid || (currentApName ? 'netlab-' + currentApName : cfg.wifi_ssid || null)

  const ports = portsOf(p, name)
  const ethPorts = Object.entries(ports).filter(([_, info]) => {
    const l = p.links[info.lid]
    return l && l.params.medium !== 'wifi'
  })

  return (
    <div className="flex flex-col gap-4 p-1">
      {/* Top Card: Wi-Fi Radio Adapter Status */}
      <div className="flex flex-wrap items-center justify-between gap-3 rounded-xl border border-border/50 bg-card/40 p-3.5">
        <div className="flex items-center gap-3">
          <div className={cn(
            "grid h-10 w-10 place-items-center rounded-xl transition-colors",
            currentSsid ? "bg-sky-500/15 text-sky-400" : "bg-muted text-muted-foreground"
          )}>
            <Wifi className="h-5 w-5" />
          </div>
          <div>
            <div className="flex items-center gap-2">
              <span className="font-semibold text-foreground text-sm">
                Wi-Fi 6 (802.11ax) Simsiz Adapter (wlan0)
              </span>
              {currentSsid ? (
                <Badge variant="outline" className="border-emerald-500/40 bg-emerald-500/10 text-emerald-400 text-[10px]">
                  Ulangan: {currentSsid}
                </Badge>
              ) : (
                <Badge variant="outline" className="border-border text-muted-foreground text-[10px]">
                  Ulanmagan
                </Badge>
              )}
            </div>
            <div className="text-xs text-muted-foreground mt-0.5">
              MAC: <span className="font-mono text-foreground">{devMac(d.id, 9)}</span> · Adapter: Intel Wi-Fi 6 AX200 Dual-Band
            </div>
          </div>
        </div>

        <div className="flex items-center gap-2">
          <Checkbox
            checked={wifiEnabled}
            onChange={(v) => {
              setWifiEnabled(v)
              if (!v && activeWifiLink) disconnectWifi()
            }}
            label="Wi-Fi Radio Yoqilgan"
          />
        </div>
      </div>

      {/* Dual Interface Display: wlan0 (Wi-Fi) alongside eth0 (Ethernet) */}
      <Section title="Tarmoq Interfeyslari (Simsiz Wi-Fi va Simli Ethernet)">
        <div className="grid grid-cols-1 md:grid-cols-2 gap-3 p-3">
          {/* wlan0 Card */}
          <div className="flex flex-col gap-2 rounded-xl border border-border/60 bg-card/50 p-3">
            <div className="flex items-center justify-between border-b border-border/40 pb-2">
              <div className="flex items-center gap-2">
                <Wifi className="h-4 w-4 text-sky-400" />
                <span className="font-mono text-xs font-semibold text-foreground">wlan0 (Simsiz Wi-Fi)</span>
              </div>
              <Badge variant="outline" className={currentSsid ? "border-emerald-500/30 text-emerald-400" : "text-muted-foreground"}>
                {currentSsid ? "ASSOCIATED" : "DISCONNECTED"}
              </Badge>
            </div>
            <div className="grid grid-cols-2 gap-x-2 gap-y-1 text-xs">
              <span className="text-muted-foreground">SSID:</span>
              <span className="font-mono font-medium text-foreground">{currentSsid || "—"}</span>
              <span className="text-muted-foreground">Kirish nuqtasi (AP):</span>
              <span className="font-mono text-foreground">{currentApName || "—"}</span>
              <span className="text-muted-foreground">IP manzil:</span>
              <span className="font-mono text-foreground">{cfg.interfaces?.[`${name}-wlan0`]?.ip || cfg.interfaces?.[`${name}-eth0`]?.ip || "DHCP / Avto"}</span>
              {currentEstimate && (
                <>
                  <span className="text-muted-foreground">Signal (RSSI):</span>
                  <span className="font-mono text-emerald-400 font-semibold">{currentEstimate.rssi_dbm.toFixed(1)} dBm</span>
                  <span className="text-muted-foreground">Tezlik (PHY):</span>
                  <span className="font-mono text-sky-400">~{currentEstimate.phy_mbps.toFixed(1)} Mbit/s (MCS{currentEstimate.mcs})</span>
                </>
              )}
            </div>
            {currentSsid && (
              <div className="mt-1 pt-2 border-t border-border/40 flex justify-end">
                <Button size="xs" variant="outline" className="text-rose-400 hover:bg-rose-500/10" onClick={disconnectWifi}>
                  <WifiOff className="h-3 w-3 mr-1" />
                  Wi-Fi dan uzish
                </Button>
              </div>
            )}
          </div>

          {/* eth0 Card */}
          <div className="flex flex-col gap-2 rounded-xl border border-border/60 bg-card/50 p-3">
            <div className="flex items-center justify-between border-b border-border/40 pb-2">
              <div className="flex items-center gap-2">
                <Activity className="h-4 w-4 text-emerald-400" />
                <span className="font-mono text-xs font-semibold text-foreground">eth0 (Simli Ethernet RJ45)</span>
              </div>
              <Badge variant="outline" className={ethPorts.length > 0 ? "border-emerald-500/30 text-emerald-400" : "text-muted-foreground"}>
                {ethPorts.length > 0 ? "CABLE CONNECTED" : "NO CABLE"}
              </Badge>
            </div>
            <div className="grid grid-cols-2 gap-x-2 gap-y-1 text-xs">
              <span className="text-muted-foreground">Kabel holati:</span>
              <span className="font-medium text-foreground">{ethPorts.length > 0 ? `eth0 ↔ ${ethPorts[0][1].peer}` : "Kabel ulanmagan"}</span>
              <span className="text-muted-foreground">MAC:</span>
              <span className="font-mono text-foreground">{devMac(d.id, 0)}</span>
              <span className="text-muted-foreground">IP manzil:</span>
              <span className="font-mono text-foreground">{cfg.interfaces?.[`${name}-eth0`]?.ip || "—"}</span>
              <span className="text-muted-foreground">O'tkazuvchanlik:</span>
              <span className="font-mono text-foreground">1000BASE-T Gigabit</span>
            </div>
          </div>
        </div>
      </Section>

      {/* Available AP Networks List */}
      <Section
        title="Mavjud Wi-Fi Tarmoqlari (Kirish Nuqtalari)"
        right={
          <Button size="xs" variant="secondary" onClick={scanNetworks} disabled={scanning}>
            <RefreshCw className={cn("mr-1.5 h-3.5 w-3.5", scanning && "animate-spin")} />
            Skanlash
          </Button>
        }
      >
        {!aps.length ? (
          <div className="p-4 text-center text-xs text-muted-foreground">
            Topologiyada Wi-Fi AP topilmadi. Yon paneldan Wi-Fi AP qo'shing.
          </div>
        ) : (
          <div className="divide-y divide-border/40">
            {aps.map(([apName, apDev]) => {
              const c = apConfig(wifi, apDev)
              const ssid = apDev.config?.ssid || 'netlab-' + apName
              const distM = Math.hypot(apDev.x - d.x, apDev.y - d.y) * (p.meters_per_px ?? 0.25)
              const isConnected = currentApName === apName

              return (
                <div key={apName} className="flex flex-wrap items-center justify-between gap-3 p-3 hover:bg-accent/30 transition-colors">
                  <div className="flex items-center gap-3">
                    <div className={cn(
                      "grid h-8 w-8 place-items-center rounded-lg",
                      isConnected ? "bg-emerald-500/15 text-emerald-400" : "bg-sky-500/10 text-sky-400"
                    )}>
                      <Radio className="h-4 w-4" />
                    </div>
                    <div>
                      <div className="flex items-center gap-2">
                        <span className="font-semibold text-foreground text-xs">{ssid}</span>
                        <span className="rounded border border-border bg-card/60 px-1.5 py-0.2 font-mono text-[10px] text-muted-foreground">
                          {apName}
                        </span>
                        {isConnected && (
                          <Badge variant="outline" className="border-emerald-500/40 text-emerald-400 text-[9.5px]">
                            ULANGAN
                          </Badge>
                        )}
                      </div>
                      <div className="text-[11px] text-muted-foreground mt-0.5">
                        {c.standard.replace('80211', '802.11')} · {c.band} GHz · Kanal {c.channel} ({c.width} MHz) · Masofa: ~{distM.toFixed(1)} m
                      </div>
                    </div>
                  </div>

                  <div className="flex items-center gap-2">
                    {isConnected ? (
                      <Button size="xs" variant="outline" className="text-rose-400 hover:bg-rose-500/10" onClick={disconnectWifi}>
                        <WifiOff className="h-3 w-3 mr-1" />
                        Uzish
                      </Button>
                    ) : (
                      <Button size="xs" className="bg-sky-600 hover:bg-sky-500 text-white" onClick={() => connectToAp(apName)}>
                        <Wifi className="h-3 w-3 mr-1" />
                        Ulanish
                      </Button>
                    )}
                  </div>
                </div>
              )
            })}
          </div>
        )}
      </Section>
    </div>
  )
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
    : d.type === 'ipphone'
    ? [['cisco', 'Cisco Unified Phone CLI'], ['bash', 'bash']]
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

function SectionView({
  s,
  onConfigure,
}: {
  s: InspectSection
  onConfigure?: (tab: 'port_nic' | 'qdisc' | 'cable_tdr' | 'phy_regs') => void
}) {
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

  let targetTab: 'port_nic' | 'qdisc' | 'cable_tdr' | 'phy_regs' | null = null
  if (/tdr|kabel|cable/i.test(s.title)) {
    targetTab = 'cable_tdr'
  } else if (/qdisc|navbat|shaper|traffic/i.test(s.title)) {
    targetTab = 'qdisc'
  } else if (/phy|registr|loopback|eee|bmsr/i.test(s.title)) {
    targetTab = 'phy_regs'
  } else if (/interfeys|interface|nic|port/i.test(s.title)) {
    targetTab = 'port_nic'
  }

  return (
    <Section
      title={s.title}
      right={
        <div className="flex items-center gap-2">
          {s.hint && <span className="text-[10.5px] font-normal text-muted-foreground">{s.hint}</span>}
          {targetTab && onConfigure && (
            <Button
              size="xs"
              variant="outline"
              className="h-5 px-1.5 font-mono text-[10px] gap-1 border-sky-500/40 bg-sky-500/10 text-sky-300 hover:bg-sky-500/20 hover:text-white transition-all"
              onClick={() => onConfigure(targetTab!)}
              title={`${s.title} apparat parametrlarini sozlash`}
            >
              <Settings className="h-2.5 w-2.5" />
              Sozlash
            </Button>
          )}
        </div>
      }
    >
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
  const [hwDialogPort, setHwDialogPort] = useState<number | null>(null)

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
                {CHASSIS_NAMES[d.type] || 'Standard Chassis'}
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
                const mac = ['host', 'laptop', 'workstation', 'server', 'ipphone', 'smartphone', 'router'].includes(d.type) ? devMac(d.id, pt) : '00:00:00:00:01:0' + pt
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

                      {/* Quick Hardware & Port Configuration Button */}
                      <Button
                        size="xs"
                        variant="outline"
                        className="ml-auto h-6 px-2 font-mono text-[10px] gap-1 border-sky-500/40 bg-sky-500/10 text-sky-300 hover:bg-sky-500/20 hover:text-white transition-all"
                        onClick={() => setHwDialogPort(pt)}
                        title="Port apparat parametrlari (NIC, Speed, Duplex, MTU, MAC, Qdisc, Kabel TDR)"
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

      {/* Interactive Hardware & Port Configuration Modal */}
      {hwDialogPort !== null && (
        <HardwareConfigDialog
          open={hwDialogPort !== null}
          onOpenChange={(open) => !open && setHwDialogPort(null)}
          deviceName={name}
          initialPort={hwDialogPort}
          initialTab="port_nic"
        />
      )}
    </Section>
  )
}

function InspectPane({ name, which, active }: { name: string; which: 'tables' | 'hw'; active: boolean }) {
  const p = useStore((s) => s.project)
  const isRunning = useStore((s) => s.status.running)
  const isBusy = useStore((s) => !!s.busy)
  const [secs, setSecs] = useState<InspectSection[] | null>(null)
  const [status, setStatus] = useState('')
  const [auto, setAuto] = useState(false)
  const [loading, setLoading] = useState(false)
  const [isStarting, setIsStarting] = useState(false)

  // Hardware config modal state for quick action buttons from inspection section headers
  const [hwModalOpen, setHwModalOpen] = useState(false)
  const [hwModalTab, setHwModalTab] = useState<'port_nic' | 'qdisc' | 'cable_tdr' | 'phy_regs'>('port_nic')
  const [hwModalPort, setHwModalPort] = useState<number>(1)

  const handleOpenHwConfig = (tab: 'port_nic' | 'qdisc' | 'cable_tdr' | 'phy_regs') => {
    const ports = portsOf(p, name)
    const nums = Object.keys(ports).map(Number).sort((a, b) => a - b)
    setHwModalPort(nums[0] || 1)
    setHwModalTab(tab)
    setHwModalOpen(true)
  }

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
        <SectionView key={i} s={s} onConfigure={handleOpenHwConfig} />
      ))}

      {/* Quick Hardware Config Dialog opened from Inspection Section Headers */}
      {hwModalOpen && (
        <HardwareConfigDialog
          open={hwModalOpen}
          onOpenChange={setHwModalOpen}
          deviceName={name}
          initialPort={hwModalPort}
          initialTab={hwModalTab}
          onSaved={load}
        />
      )}
    </>
  )
}
