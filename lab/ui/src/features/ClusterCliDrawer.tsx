import React, { useEffect, useMemo, useState } from 'react'
import {
  AlertCircle,
  Check,
  CheckCircle2,
  Clock,
  Copy,
  ExternalLink,
  Loader2,
  Maximize2,
  Send,
  Sparkles,
  Terminal,
  Trash2,
  X,
} from 'lucide-react'
import { DeviceIcon } from '@/components/DeviceIcon'
import { Button } from '@/components/ui/button'
import { Dialog } from '@/components/ui/dialog'
import { toast } from '@/components/ui/toast'
import { api, formatApiError } from '@/lib/api'
import { devLabel, openWin, useStore, type Win } from '@/lib/store'
import { WindowFrame } from './WindowFrame'
import { cn } from '@/lib/utils'

export type TargetGroup = 'all' | 'routers' | 'switches' | 'hosts' | 'selected'

export interface ClusterDeviceResult {
  output: string
  error: string
  returncode: number
  elapsed_ms: number
  ok: boolean
}

export interface PresetCommand {
  id: string
  name: string
  command: string
  target_group: TargetGroup | string
  description: string
}

export const DEFAULT_PRESETS: PresetCommand[] = [
  {
    id: 'show_ip_route',
    name: 'show ip route',
    command: 'show ip route',
    target_group: 'routers',
    description: "Routerlar marshrutlash jadvalini (RIB/FIB) ko'rish",
  },
  {
    id: 'show_ip_int_brief',
    name: 'show ip int brief',
    command: 'show ip int brief',
    target_group: 'all',
    description: "Barcha interfeyslarning IP va UP/DOWN holati",
  },
  {
    id: 'ip_addr',
    name: 'ip a',
    command: 'ip a',
    target_group: 'all',
    description: "Barcha interfeyslar va IP/MAC manzillar",
  },
  {
    id: 'ip_route',
    name: 'ip r',
    command: 'ip r',
    target_group: 'hosts',
    description: "Host va serverlarning Linux yadrosi marshrutlari",
  },
  {
    id: 'ping_mesh',
    name: 'ping <dst>',
    command: 'ping pc2 -c 3',
    target_group: 'hosts',
    description: "Tugunlararo ICMP ping ulanish sinovi",
  },
  {
    id: 'traceroute',
    name: 'traceroute <dst>',
    command: 'traceroute pc2',
    target_group: 'hosts',
    description: "Oraliq xoplar va kechikish yo'li tahlili",
  },
  {
    id: 'ospf_neighbors',
    name: 'show ip ospf neighbor',
    command: 'show ip ospf neighbor',
    target_group: 'routers',
    description: "OSPF qo'shnichilik aloqalari holati",
  },
  {
    id: 'bgp_summary',
    name: 'show bgp summary',
    command: 'show bgp summary',
    target_group: 'routers',
    description: "BGP sessiyalari va qabul qilingan marshrutlar",
  },
  {
    id: 'flows',
    name: 'flows',
    command: 'flows',
    target_group: 'switches',
    description: "OpenFlow switchlardagi Flow-table qoidalari",
  },
  {
    id: 'fdb',
    name: 'fdb',
    command: 'fdb',
    target_group: 'switches',
    description: "Switch o'rgangan L2 MAC manzillar jadvali",
  },
  {
    id: 'arp',
    name: 'arp',
    command: 'arp',
    target_group: 'all',
    description: "ARP keshi (IP -> MAC mosliklari)",
  },
  {
    id: 'hostname',
    name: 'hostname',
    command: 'hostname',
    target_group: 'all',
    description: "Qurilma tarmoq identifikatori",
  },
]

export function ClusterCliContent({
  isWindow = false,
  onClose,
}: {
  isWindow?: boolean
  onClose?: () => void
}) {
  const project = useStore((s) => s.project)
  const status = useStore((s) => s.status)
  const selection = useStore((s) => s.selection)

  const [activeGroup, setActiveGroup] = useState<TargetGroup>('all')
  const [selectedDevices, setSelectedDevices] = useState<string[]>([])
  const [command, setCommand] = useState('show ip int brief')
  const [timeoutSec, setTimeoutSec] = useState(5.0)
  const [loading, setLoading] = useState(false)
  const [history, setHistory] = useState<string[]>([
    'show ip int brief',
    'show ip route',
    'ip a',
    'ping pc2 -c 3',
  ])
  const [historyIndex, setHistoryIndex] = useState(-1)
  const [results, setResults] = useState<Record<string, ClusterDeviceResult>>({})
  const [copiedKey, setCopiedKey] = useState<string | null>(null)
  const [maximizedDevice, setMaximizeDevice] = useState<string | null>(null)
  const [filterQuery, setFilterQuery] = useState('')

  const devicesMap = project.devices || {}
  const allDeviceNames = useMemo(() => Object.keys(devicesMap), [devicesMap])

  // Qurilmalar guruhlari
  const groups = useMemo(() => {
    const routers = allDeviceNames.filter((d) => ['router', 'sdnrouter'].includes(devicesMap[d]?.type))
    const switches = allDeviceNames.filter((d) => ['switch', 'p4switch', 'wifiap'].includes(devicesMap[d]?.type))
    const hosts = allDeviceNames.filter((d) => ['host', 'laptop', 'workstation', 'tablet', 'server', 'iot', 'ipphone', 'smartphone'].includes(devicesMap[d]?.type))

    let selected: string[] = []
    if (selection) {
      if (selection.kind === 'device') selected = [selection.id]
      else if (selection.kind === 'multi') selected = selection.ids || []
    }

    return {
      all: allDeviceNames,
      routers,
      switches,
      hosts,
      selected,
    }
  }, [allDeviceNames, devicesMap, selection])

  // Guruh o'zgarganda tanlangan qurilmalar ro'yxatini yangilash
  useEffect(() => {
    const targets = groups[activeGroup] || []
    setSelectedDevices(targets)
  }, [activeGroup, groups])

  // Buyruqni klasterga yuborish
  const handleExecute = async (cmdToRun?: string) => {
    const targetCmd = (cmdToRun !== undefined ? cmdToRun : command).trim()
    if (!targetCmd) {
      toast("Iltimos, buyruq kiriting", 'warn')
      return
    }

    if (!status.running) {
      toast("Tarmoq ishga tushirilmagan! Avval 'Boshlash' tugmasini bosing.", 'error')
      return
    }

    if (selectedDevices.length === 0) {
      toast("Hech qaysi qurilma tanlanmagan!", 'warn')
      return
    }

    setLoading(true)
    if (!history.includes(targetCmd)) {
      setHistory((prev) => [targetCmd, ...prev.slice(0, 19)])
    }
    setHistoryIndex(-1)

    try {
      const res = await api.post<Record<string, ClusterDeviceResult>>('/api/net/cluster/exec', {
        devices: selectedDevices,
        command: targetCmd,
        timeout: timeoutSec,
      })
      setResults(res || {})
      const successCount = Object.values(res || {}).filter((r) => r.ok).length
      toast(`Klaster buyrug'i yakunlandi: ${successCount}/${selectedDevices.length} qurilma OK`, 'ok')
    } catch (e: unknown) {
      toast(`Ijro xatosi: ${formatApiError(e)}`, 'error')
    } finally {
      setLoading(false)
    }
  }

  // Tarix bo'ylab harakatlanish (Up / Down)
  const handleKeyDown = (e: React.KeyboardEvent<HTMLInputElement>) => {
    if (e.key === 'Enter') {
      e.preventDefault()
      handleExecute()
    } else if (e.key === 'ArrowUp') {
      e.preventDefault()
      if (history.length > 0) {
        const nextIdx = Math.min(historyIndex + 1, history.length - 1)
        setHistoryIndex(nextIdx)
        setCommand(history[nextIdx])
      }
    } else if (e.key === 'ArrowDown') {
      e.preventDefault()
      if (historyIndex > 0) {
        const nextIdx = historyIndex - 1
        setHistoryIndex(nextIdx)
        setCommand(history[nextIdx])
      } else if (historyIndex === 0) {
        setHistoryIndex(-1)
        setCommand('')
      }
    }
  }

  // Qurilmani tanlash/olib tashlash
  const toggleDevice = (dev: string) => {
    setSelectedDevices((prev) =>
      prev.includes(dev) ? prev.filter((d) => d !== dev) : [...prev, dev]
    )
  }

  // Bitta kartochka matnini nusxalash
  const copyCardOutput = (dev: string, text: string) => {
    navigator.clipboard.writeText(text)
    setCopiedKey(dev)
    toast(`${dev} chiqishi nusxalandi`, 'ok')
    setTimeout(() => setCopiedKey(null), 1800)
  }

  // Barcha natijalarni Markdown hisobot sifatida nusxalash
  const copyAllMarkdown = () => {
    const lines = [
      `# NetLab Cluster CLI Natijalari`,
      `Buyruq: \`${command}\``,
      `Vaqt: ${new Date().toLocaleString()}`,
      `Qurilmalar: ${selectedDevices.join(', ')}`,
      '',
    ]
    for (const dev of selectedDevices) {
      const res = results[dev]
      lines.push(`## Qurilma: ${dev} (${devicesMap[dev]?.type || 'unknown'})`)
      if (res) {
        lines.push(`Holat: ${res.ok ? 'OK' : 'XATO'} | Vaqt: ${res.elapsed_ms} ms`)
        lines.push('```')
        lines.push(res.output || res.error || '(bo\'sh chiqish)')
        lines.push('```')
      } else {
        lines.push('(Buyruq bajarilmagan)')
      }
      lines.push('')
    }
    navigator.clipboard.writeText(lines.join('\n'))
    setCopiedKey('__all__')
    toast("Barcha natijalar Markdown sifatida nusxalandi", 'ok')
    setTimeout(() => setCopiedKey(null), 1800)
  }

  // Ko'rsatiladigan qurilmalar (qidiruv filtri bilan)
  const displayDevices = useMemo(() => {
    return selectedDevices.filter((d) => {
      if (!filterQuery.trim()) return true
      const q = filterQuery.toLowerCase()
      const dType = devicesMap[d]?.type?.toLowerCase() || ''
      const out = results[d]?.output?.toLowerCase() || ''
      return d.toLowerCase().includes(q) || dType.includes(q) || out.includes(q)
    })
  }, [selectedDevices, filterQuery, devicesMap, results])

  return (
    <div className="flex h-full w-full flex-col overflow-hidden bg-background/95 text-foreground">
      {/* ─── 1. Yuqori Boshqaruv Paneli (Toolbar & Guruhlar) ─── */}
      <div className="flex flex-wrap items-center justify-between gap-2.5 border-b border-border/60 bg-card/40 px-3.5 py-2 backdrop-blur">
        {/* Guruh selektorlari */}
        <div className="flex flex-wrap items-center gap-1.5 text-xs">
          <span className="font-semibold text-muted-foreground mr-1 text-[11px] uppercase tracking-wider">
            Guruh:
          </span>
          {(
            [
              { id: 'all', label: 'Barchasi', count: groups.all.length },
              { id: 'routers', label: 'Routerlar', count: groups.routers.length },
              { id: 'switches', label: 'Switchlar', count: groups.switches.length },
              { id: 'hosts', label: 'Hostlar', count: groups.hosts.length },
              { id: 'selected', label: 'Tanlanganlar', count: groups.selected.length },
            ] as const
          ).map((g) => (
            <button
              key={g.id}
              onClick={() => setActiveGroup(g.id)}
              className={cn(
                'flex items-center gap-1.5 rounded-md px-2.5 py-1 font-medium transition-all text-xs',
                activeGroup === g.id
                  ? 'bg-primary text-primary-foreground shadow-sm font-semibold'
                  : 'bg-muted/70 text-muted-foreground hover:bg-muted hover:text-foreground'
              )}
            >
              <span>{g.label}</span>
              <span
                className={cn(
                  'rounded-full px-1.5 py-0.2 text-[10px] font-mono',
                  activeGroup === g.id
                    ? 'bg-primary-foreground/20 text-primary-foreground'
                    : 'bg-background/80 text-foreground/80'
                )}
              >
                {g.count}
              </span>
            </button>
          ))}
        </div>

        {/* Tezkor amallar */}
        <div className="flex items-center gap-1.5">
          <input
            type="text"
            value={filterQuery}
            onChange={(e) => setFilterQuery(e.target.value)}
            placeholder="Qidiruv / filtr…"
            className="rounded border border-border/60 bg-background/60 px-2 py-1 text-xs text-foreground placeholder:text-muted-foreground w-32 focus:outline-none focus:border-primary"
          />

          <Button
            size="xs"
            variant="outline"
            onClick={copyAllMarkdown}
            className="h-7 gap-1 text-[11px]"
            title="Barcha natijalarni Markdown formatida nusxalash"
          >
            {copiedKey === '__all__' ? <Check className="h-3.5 w-3.5 text-emerald-500" /> : <Copy className="h-3.5 w-3.5" />}
            <span>Nusxalash</span>
          </Button>

          <Button
            size="xs"
            variant="outline"
            onClick={() => setResults({})}
            className="h-7 gap-1 text-[11px]"
            title="Natijalarni tozalash"
          >
            <Trash2 className="h-3.5 w-3.5 text-muted-foreground" />
            <span>Tozalash</span>
          </Button>

          {!isWindow && (
            <Button
              size="xs"
              variant="outline"
              onClick={() => openWin('cluster_cli', 'main', { w: 1040, h: 680 })}
              className="h-7 gap-1 text-[11px] text-primary"
              title="Alohida suzuvchi oynada ochish"
            >
              <ExternalLink className="h-3.5 w-3.5" />
              <span>Oynada ochish</span>
            </Button>
          )}

          {onClose && (
            <Button size="icon" variant="ghost" className="h-7 w-7 text-muted-foreground" onClick={onClose}>
              <X className="h-4 w-4" />
            </Button>
          )}
        </div>
      </div>

      {/* ─── 2. Maqsadli Qurilmalar Chiplari (Toggleable Target Chips) ─── */}
      <div className="flex flex-wrap items-center gap-1.5 border-b border-border/40 bg-muted/20 px-3.5 py-1.5 text-xs">
        <span className="text-[11px] text-muted-foreground">
          Nishonlar ({selectedDevices.length} ta):
        </span>
        {groups[activeGroup].map((dev) => {
          const isIncluded = selectedDevices.includes(dev)
          const dType = devicesMap[dev]?.type
          return (
            <button
              key={dev}
              onClick={() => toggleDevice(dev)}
              className={cn(
                'flex items-center gap-1 rounded-full border px-2 py-0.5 text-[11px] font-mono transition-colors',
                isIncluded
                  ? 'border-primary/40 bg-primary/10 text-primary font-medium'
                  : 'border-border/60 bg-background/50 text-muted-foreground line-through opacity-60'
              )}
              title={`${dev} (${devLabel(dType || '')}) - bosing qo'shish/chiqarish uchun`}
            >
              <DeviceIcon type={dType || 'host'} size={12} />
              <span>{dev}</span>
            </button>
          )
        })}
      </div>

      {/* ─── 3. Tezkor Diagnostika Presets Menyusi ─── */}
      <div className="flex items-center gap-1.5 overflow-x-auto border-b border-border/40 px-3.5 py-1.5 text-xs scrollbar-none bg-card/20">
        <span className="flex items-center gap-1 text-[11px] font-medium text-amber-500 shrink-0">
          <Sparkles className="h-3 w-3" />
          <span>Presets:</span>
        </span>
        {DEFAULT_PRESETS.map((p) => (
          <button
            key={p.id}
            onClick={() => {
              setCommand(p.command)
              handleExecute(p.command)
            }}
            className="shrink-0 rounded-md border border-border/60 bg-card/60 px-2 py-0.5 text-[11px] font-mono text-muted-foreground hover:border-primary/50 hover:bg-primary/10 hover:text-primary transition-colors"
            title={p.description}
          >
            {p.name}
          </button>
        ))}
      </div>

      {/* ─── 4. Buyruq Kiritish Satri (Broadcast Terminal Bar) ─── */}
      <div className="flex items-center gap-2 border-b border-border/60 bg-zinc-950 px-3.5 py-2 font-mono text-xs">
        <div className="flex items-center gap-1.5 text-emerald-400 font-bold shrink-0">
          <Terminal className="h-4 w-4" />
          <span>cluster#</span>
        </div>

        <input
          type="text"
          value={command}
          onChange={(e) => setCommand(e.target.value)}
          onKeyDown={handleKeyDown}
          placeholder="Masalan: show ip route, show ip int brief, ip a, ping pc2 -c 3 ... (Enter bilan yuborish)"
          disabled={loading}
          className="flex-1 bg-transparent px-2 py-1 text-emerald-300 placeholder:text-zinc-600 focus:outline-none text-[12.5px]"
          autoFocus
        />

        {/* Timeout selektori */}
        <div className="flex items-center gap-1 text-[11px] text-zinc-400 shrink-0">
          <Clock className="h-3 w-3" />
          <select
            value={timeoutSec}
            onChange={(e) => setTimeoutSec(Number(e.target.value))}
            className="rounded bg-zinc-900 border border-zinc-700 px-1 py-0.5 text-zinc-300 text-[11px] focus:outline-none"
          >
            <option value={2.0}>2s</option>
            <option value={5.0}>5s</option>
            <option value={10.0}>10s</option>
            <option value={20.0}>20s</option>
          </select>
        </div>

        {/* Bajarish / Yuborish Tugmasi */}
        <Button
          size="sm"
          onClick={() => handleExecute()}
          disabled={loading || selectedDevices.length === 0}
          className="h-7 gap-1.5 bg-emerald-600 hover:bg-emerald-500 text-white font-sans text-xs shrink-0"
        >
          {loading ? (
            <>
              <Loader2 className="h-3.5 w-3.5 animate-spin" />
              <span>Yuborilmoqda…</span>
            </>
          ) : (
            <>
              <Send className="h-3.5 w-3.5" />
              <span>Bajarish (Enter)</span>
            </>
          )}
        </Button>
      </div>

      {/* ─── 5. Natijalar Kartochkalari (Split Terminal Cards) ─── */}
      <div className="flex-1 min-h-0 overflow-y-auto p-3.5 bg-muted/10">
        {selectedDevices.length === 0 ? (
          <div className="flex h-full flex-col items-center justify-center text-center text-muted-foreground p-6">
            <Terminal className="h-10 w-10 opacity-30 mb-2" />
            <p className="text-sm font-medium">Hech qaysi qurilma tanlanmagan</p>
            <p className="text-xs text-muted-foreground mt-1">
              Yuqoridagi guruhlardan birini tanlang yoki qurilmalar chiplarini bosing.
            </p>
          </div>
        ) : (
          <div className="grid grid-cols-1 md:grid-cols-2 xl:grid-cols-3 gap-3.5">
            {displayDevices.map((dev) => {
              const res = results[dev]
              const dInfo = devicesMap[dev] || {}
              const isOk = res ? res.ok : null

              return (
                <div
                  key={dev}
                  className={cn(
                    'flex flex-col rounded-xl border bg-card/90 shadow-sm overflow-hidden transition-all',
                    isOk === true
                      ? 'border-emerald-500/30'
                      : isOk === false
                      ? 'border-red-500/40'
                      : 'border-border/60'
                  )}
                >
                  {/* Kartochka Sarlovhasi (Header) */}
                  <div className="flex items-center justify-between border-b border-border/50 bg-card/95 px-3 py-1.5 text-xs backdrop-blur">
                    <div className="flex items-center gap-2 min-w-0">
                      <DeviceIcon type={dInfo.type || 'host'} size={15} />
                      <span className="font-bold text-foreground font-mono">{dev}</span>
                      <span className="rounded bg-muted px-1.5 py-0.2 text-[10px] text-muted-foreground">
                        {devLabel(dInfo.type || '')}
                      </span>
                    </div>

                    <div className="flex items-center gap-1.5 shrink-0">
                      {res && (
                        <>
                          <span
                            className={cn(
                              'flex items-center gap-0.5 rounded px-1.5 py-0.2 text-[10px] font-bold font-mono',
                              res.ok
                                ? 'bg-emerald-500/15 text-emerald-400'
                                : 'bg-red-500/15 text-red-400'
                            )}
                          >
                            {res.ok ? <CheckCircle2 className="h-3 w-3" /> : <AlertCircle className="h-3 w-3" />}
                            <span>{res.ok ? 'OK' : `ERR(${res.returncode})`}</span>
                          </span>

                          <span className="text-[10px] font-mono text-muted-foreground">
                            {res.elapsed_ms}ms
                          </span>
                        </>
                      )}

                      {/* Kartochkadan nusxalash */}
                      {res && (
                        <button
                          onClick={() => copyCardOutput(dev, res.output || res.error || '')}
                          className="rounded p-1 text-muted-foreground hover:bg-muted hover:text-foreground transition-colors"
                          title="Nusxalash"
                        >
                          {copiedKey === dev ? (
                            <Check className="h-3 w-3 text-emerald-500" />
                          ) : (
                            <Copy className="h-3 w-3" />
                          )}
                        </button>
                      )}

                      {/* Kartochkani kattalashtirib ko'rish */}
                      {res && (
                        <button
                          onClick={() => setMaximizeDevice(dev)}
                          className="rounded p-1 text-muted-foreground hover:bg-muted hover:text-foreground transition-colors"
                          title="Kattalashtirish"
                        >
                          <Maximize2 className="h-3 w-3" />
                        </button>
                      )}
                    </div>
                  </div>

                  {/* Kartochka Tanasi (Terminal Output Body) */}
                  <div className="relative flex-1 min-h-[140px] max-h-[260px] overflow-auto bg-zinc-950 p-2.5 font-mono text-[11.5px] leading-relaxed text-zinc-200">
                    {loading && !res ? (
                      <div className="flex h-full items-center justify-center gap-2 text-zinc-500 text-xs">
                        <Loader2 className="h-4 w-4 animate-spin text-primary" />
                        <span>Buyruq bajarilmoqda…</span>
                      </div>
                    ) : res ? (
                      <div>
                        {res.output ? (
                          <pre className="whitespace-pre-wrap break-all font-mono">
                            {res.output}
                          </pre>
                        ) : res.error ? (
                          <pre className="whitespace-pre-wrap break-all text-red-400 font-mono">
                            {res.error}
                          </pre>
                        ) : (
                          <span className="italic text-zinc-600">(Chiqish bo'sh)</span>
                        )}
                      </div>
                    ) : (
                      <div className="flex h-full items-center justify-center text-zinc-600 italic text-xs">
                        {dev}# waiting for broadcast command...
                      </div>
                    )}
                  </div>
                </div>
              )
            })}
          </div>
        )}
      </div>

      {/* ─── 6. Kattalashtirilgan Kartochka Modali (Inspect Modal) ─── */}
      {maximizedDevice && results[maximizedDevice] && (
        <Dialog
          open={!!maximizedDevice}
          onOpenChange={(o) => {
            if (!o) setMaximizeDevice(null)
          }}
          title={
            <div className="flex items-center gap-2 text-sm font-mono">
              <DeviceIcon type={devicesMap[maximizedDevice]?.type || 'host'} size={18} />
              <span>{maximizedDevice} terminal chiqishi:</span>
              <span className="text-muted-foreground font-normal">`{command}`</span>
            </div>
          }
          className="max-w-3xl glass"
        >
          <div className="rounded-lg bg-zinc-950 p-3.5 font-mono text-xs text-zinc-200 max-h-[440px] overflow-auto border border-border/50">
            <pre className="whitespace-pre-wrap break-all">
              {results[maximizedDevice]?.output || results[maximizedDevice]?.error || '(bo\'sh)'}
            </pre>
          </div>
        </Dialog>
      )}
    </div>
  )
}

/** Suzuvchi Oyna Rejimi */
export function ClusterCliWindow({ win }: { win: Win }) {
  return (
    <WindowFrame
      win={win}
      icon={<Terminal className="h-5 w-5 text-emerald-400" />}
      title="Multi-Device Cluster CLI & Broadcast Runner"
      sub="Barcha tarmoq qurilmalarida bir vaqtda parallel diagnostika va buyruqlar"
    >
      <ClusterCliContent isWindow={true} />
    </WindowFrame>
  )
}

/** Ochiluvchi Drawer Paneli (Dock / Canvas uchun) */
export function ClusterCliDrawer({
  className,
}: {
  collapsed?: boolean
  onToggle?: () => void
  className?: string
}) {
  return (
    <div className={cn('flex flex-col h-full w-full overflow-hidden', className)}>
      <ClusterCliContent />
    </div>
  )
}
