import { useCallback, useEffect, useMemo, useRef, useState } from 'react'
import {
  Activity,
  AlertTriangle,
  ArrowDown,
  ChevronDown,
  ChevronUp,
  Download,
  Filter,
  Layers,
  Maximize2,
  Minimize2,
  Pause,
  Play,
  Trash2,
  X,
} from 'lucide-react'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { toast } from '@/components/ui/toast'
import { formatApiError, readApiError } from '@/lib/api'
import { on } from '@/lib/bus'
import { PROTO_COLORS, clock } from '@/lib/format'
import { openWin, useStore } from '@/lib/store'
import { cn } from '@/lib/utils'

export interface LivePacket {
  no: number
  id: string
  ts: number
  relTime: string
  timeStr: string
  link: string
  dir: string
  proto: string
  src: string
  dst: string
  srcIp?: string
  dstIp?: string
  srcPort?: number
  dstPort?: number
  size: number
  summary: string
  dropped: boolean
  raw: any
}

export type ProtocolFilter = 'ALL' | 'TCP' | 'UDP' | 'ICMP' | 'OSPF' | 'ARP' | 'DROPS'

// ──────────────── Wireshark Display Filter Parser ────────────────
export interface FilterResult {
  isValid: boolean
  matcher: (p: LivePacket) => boolean
  errorMessage?: string
}

export function parseWiresharkFilter(query: string): FilterResult {
  const q = query.trim()
  if (!q) {
    return { isValid: true, matcher: () => true }
  }

  try {
    // Boolean "or" separator
    const orTokens = q.split(/\s+(?:or|\|\|)\s+/i)

    const orMatchers = orTokens.map((orClause) => {
      // Boolean "and" separator
      const andTokens = orClause.trim().split(/\s+(?:and|&&)\s+/i)

      const andMatchers = andTokens.map((clause) => {
        let trimmed = clause.trim()
        let negate = false
        if (trimmed.startsWith('!') || trimmed.toLowerCase().startsWith('not ')) {
          negate = true
          trimmed = trimmed.replace(/^(!|not\s+)/i, '').trim()
        }

        let matcher: (p: LivePacket) => boolean

        // Protocol shortcut: tcp, udp, icmp, ospf, arp, dns, bgp, http, https, ssh
        const protoShortcuts = ['tcp', 'udp', 'icmp', 'ospf', 'arp', 'bgp', 'dns', 'stp', 'lldp', 'http', 'https', 'ssh']
        if (protoShortcuts.includes(trimmed.toLowerCase())) {
          const t = trimmed.toLowerCase()
          if (t === 'tcp') {
            matcher = (p) => p.proto === 'TCP' || p.proto === 'HTTP' || p.proto === 'HTTPS' || p.proto === 'SSH' || p.proto === 'BGP'
          } else if (t === 'udp') {
            matcher = (p) => p.proto === 'UDP' || p.proto === 'DNS' || p.proto === 'DHCP' || p.proto === 'NTP'
          } else {
            const target = trimmed.toUpperCase()
            matcher = (p) => p.proto === target
          }
        } else if (trimmed.toLowerCase() === 'drop' || trimmed.toLowerCase() === 'drops') {
          matcher = (p) => p.dropped
        } else if (/^ip\.addr\s*==\s*(\S+)$/i.test(trimmed)) {
          const m = trimmed.match(/^ip\.addr\s*==\s*(\S+)$/i)!
          const target = m[1].toLowerCase()
          matcher = (p) =>
            Boolean(
              (p.srcIp && p.srcIp.toLowerCase() === target) ||
              (p.dstIp && p.dstIp.toLowerCase() === target) ||
              p.src.toLowerCase().includes(target) ||
              p.dst.toLowerCase().includes(target)
            )
        } else if (/^ip\.src\s*==\s*(\S+)$/i.test(trimmed)) {
          const m = trimmed.match(/^ip\.src\s*==\s*(\S+)$/i)!
          const target = m[1].toLowerCase()
          matcher = (p) => Boolean((p.srcIp && p.srcIp.toLowerCase() === target) || p.src.toLowerCase().includes(target))
        } else if (/^ip\.dst\s*==\s*(\S+)$/i.test(trimmed)) {
          const m = trimmed.match(/^ip\.dst\s*==\s*(\S+)$/i)!
          const target = m[1].toLowerCase()
          matcher = (p) => Boolean((p.dstIp && p.dstIp.toLowerCase() === target) || p.dst.toLowerCase().includes(target))
        } else if (/^(?:tcp|udp)\.port\s*==\s*(\d+)$/i.test(trimmed) || /^port\s*==\s*(\d+)$/i.test(trimmed)) {
          const m = trimmed.match(/(?:port)\s*==\s*(\d+)$/i)!
          const port = parseInt(m[1], 10)
          matcher = (p) => p.srcPort === port || p.dstPort === port || p.summary.includes(`:${port}`)
        } else if (/^len\s*([><=!]+)\s*(\d+)$/i.test(trimmed)) {
          const m = trimmed.match(/^len\s*([><=!]+)\s*(\d+)$/i)!
          const op = m[1]
          const val = parseInt(m[2], 10)
          matcher = (p) => {
            if (op === '>') return p.size > val
            if (op === '>=') return p.size >= val
            if (op === '<') return p.size < val
            if (op === '<=') return p.size <= val
            return p.size === val
          }
        } else if (/^proto\s*==\s*(\S+)$/i.test(trimmed)) {
          const m = trimmed.match(/^proto\s*==\s*(\S+)$/i)!
          const pr = m[1].toUpperCase()
          matcher = (p) => p.proto === pr
        } else {
          // Free text search across summary, src, dst, proto, link
          const needle = trimmed.toLowerCase()
          matcher = (p) =>
            p.summary.toLowerCase().includes(needle) ||
            p.src.toLowerCase().includes(needle) ||
            p.dst.toLowerCase().includes(needle) ||
            p.proto.toLowerCase().includes(needle) ||
            p.link.toLowerCase().includes(needle)
        }

        return negate ? (p: LivePacket) => !matcher(p) : matcher
      })

      return (p: LivePacket) => andMatchers.every((fn) => fn(p))
    })

    const finalMatcher = (p: LivePacket) => orMatchers.some((fn) => fn(p))
    return { isValid: true, matcher: finalMatcher }
  } catch (err: any) {
    return {
      isValid: false,
      matcher: () => true,
      errorMessage: err.message || 'Sintaksis xatosi',
    }
  }
}

// ──────────────── Helper: Parse Raw Packet ────────────────
export function parseIncomingPacket(raw: any, seq: number, startTs: number, links: Record<string, any>): LivePacket {
  const ts = typeof raw.ts === 'number' ? raw.ts : Date.now() / 1000
  const proto = (raw.proto || 'TCP').toUpperCase()
  const linkId = raw.link || ''
  const dir = raw.dir || 'ab'
  const summary = String(raw.summary || '').trim()

  const isDropped = Boolean(
    raw.dropped ||
    /drop|reject|rst|loss|timeout|denied|unreach/i.test(summary)
  )

  let srcIp = raw.src_ip || raw.src
  let dstIp = raw.dst_ip || raw.dst
  let srcPort = raw.src_port ? Number(raw.src_port) : undefined
  let dstPort = raw.dst_port ? Number(raw.dst_port) : undefined

  // Summary ichidan IP va portlarni ajratib olish (tcpdump / mininet format)
  // Masalan: "10.0.1.10.45678 > 10.0.2.20.80: Flags [S]..."
  if (!srcIp || !dstIp) {
    const ipPortMatch = summary.match(/(?:IP\s+)?(\d{1,3}(?:\.\d{1,3}){3})(?:\.(\d+))?\s*(?:>|->)\s*(\d{1,3}(?:\.\d{1,3}){3})(?:\.(\d+))?/i)
    if (ipPortMatch) {
      srcIp = ipPortMatch[1]
      if (ipPortMatch[2]) srcPort = parseInt(ipPortMatch[2], 10)
      dstIp = ipPortMatch[3]
      if (ipPortMatch[4]) dstPort = parseInt(ipPortMatch[4], 10)
    }
  }

  // ARP format: "ARP, Request who-has 10.0.1.1 tell 10.0.1.10" or "ARP, Reply 10.0.1.1 is-at 00:00:00:00:01:01"
  if (!srcIp && /who-has\s+(\S+)\s+tell\s+(\S+)/i.test(summary)) {
    const arpMatch = summary.match(/who-has\s+(\S+)\s+tell\s+(\S+)/i)
    if (arpMatch) {
      dstIp = arpMatch[1]
      srcIp = arpMatch[2]
    }
  } else if (!srcIp && /Reply\s+(\S+)\s+is-at/i.test(summary)) {
    const replyMatch = summary.match(/Reply\s+(\S+)\s+is-at/i)
    if (replyMatch) {
      srcIp = replyMatch[1]
    }
  }

  // Link va qurilma nomlarini hisoblash
  const l = links[linkId]
  let srcDev = 'Src'
  let dstDev = 'Dst'
  if (l) {
    const [a, b] = dir === 'ba' ? [l.b, l.a] : [l.a, l.b]
    srcDev = `${a.dev}:${a.port}`
    dstDev = `${b.dev}:${b.port}`
  }

  const srcDisplay = srcIp ? (srcPort ? `${srcIp}:${srcPort}` : srcIp) : srcDev
  const dstDisplay = dstIp ? (dstPort ? `${dstIp}:${dstPort}` : dstIp) : dstDev

  // Packet length parsing
  const lenMatch = summary.match(/(?:length|len)\s*(\d+)/i)
  const size = raw.size || raw.len || (lenMatch ? parseInt(lenMatch[1], 10) : proto === 'TCP' ? 74 : proto === 'UDP' ? 68 : 64)

  const delta = (ts - startTs).toFixed(4)
  const relTime = delta.startsWith('-') ? '0.0000' : `+${delta}s`

  const dateObj = new Date(ts * 1000)
  const ms = String(dateObj.getMilliseconds()).padStart(3, '0')
  const timeStr = `${clock(ts)}.${ms}`

  return {
    no: seq,
    id: `pkt_${ts}_${seq}`,
    ts,
    relTime,
    timeStr,
    link: linkId,
    dir,
    proto,
    src: srcDisplay,
    dst: dstDisplay,
    srcIp,
    dstIp,
    srcPort,
    dstPort,
    size,
    summary: summary || `${proto} freym uzatmasi`,
    dropped: isDropped,
    raw: {
      ...raw,
      no: seq,
      ts,
      proto,
      src_ip: srcIp,
      dst_ip: dstIp,
      src_port: srcPort,
      dst_port: dstPort,
      size,
      summary,
      link: linkId,
      dir,
      dropped: isDropped,
    },
  }
}

// ──────────────── LivePacketDrawer Asosiy Komponenti ────────────────
export interface LivePacketDrawerProps {
  collapsed?: boolean
  onToggle?: () => void
  onClose?: () => void
  standalone?: boolean
  className?: string
}

export function LivePacketDrawer({
  collapsed = false,
  onToggle,
  onClose,
  standalone: _standalone = false,
  className,
}: LivePacketDrawerProps) {
  const project = useStore((s) => s.project)
  const isRunning = useStore((s) => s.status.running)

  const [packets, setPackets] = useState<LivePacket[]>([])
  const [filterQuery, setFilterQuery] = useState('')
  const [activeProto, setActiveProto] = useState<ProtocolFilter>('ALL')
  const [autoScroll, setAutoScroll] = useState(true)
  const [paused, setPaused] = useState(false)
  const [selectedPkt, setSelectedPkt] = useState<LivePacket | null>(null)
  const [expanded, setExpanded] = useState(false)
  const [viewTimeMode, setViewTimeMode] = useState<'abs' | 'rel'>('abs')

  const packetsRef = useRef<LivePacket[]>([])
  const seqRef = useRef(1)
  const startTsRef = useRef<number>(Date.now() / 1000)
  const pausedRef = useRef(paused)
  pausedRef.current = paused

  const tableBodyRef = useRef<HTMLDivElement>(null)
  const isUserScrollingRef = useRef(false)

  // Statistika: Chip tugmalarida ko'rsatiladigan paketlar soni
  const stats = useMemo(() => {
    let tcp = 0, udp = 0, icmp = 0, ospf = 0, arp = 0, drops = 0
    for (const p of packets) {
      if (p.dropped) drops++
      const pr = p.proto
      if (pr === 'TCP' || pr === 'HTTP' || pr === 'HTTPS' || pr === 'SSH' || pr === 'BGP') tcp++
      else if (pr === 'UDP' || pr === 'DNS' || pr === 'DHCP' || pr === 'NTP') udp++
      else if (pr === 'ICMP') icmp++
      else if (pr === 'OSPF') ospf++
      else if (pr === 'ARP') arp++
    }
    return { all: packets.length, tcp, udp, icmp, ospf, arp, drops }
  }, [packets])

  // Wireshark filtri kompilyatsiyasi
  const filterResult = useMemo(() => {
    return parseWiresharkFilter(filterQuery)
  }, [filterQuery])

  // Filtrlangan paketlar ro'yxati
  const filteredPackets = useMemo(() => {
    let list = packets

    // 1. Protokol Chip Filter
    if (activeProto === 'TCP') list = list.filter((p) => p.proto === 'TCP' || p.proto === 'HTTP' || p.proto === 'HTTPS' || p.proto === 'SSH' || p.proto === 'BGP')
    else if (activeProto === 'UDP') list = list.filter((p) => p.proto === 'UDP' || p.proto === 'DNS' || p.proto === 'DHCP' || p.proto === 'NTP')
    else if (activeProto === 'ICMP') list = list.filter((p) => p.proto === 'ICMP')
    else if (activeProto === 'OSPF') list = list.filter((p) => p.proto === 'OSPF')
    else if (activeProto === 'ARP') list = list.filter((p) => p.proto === 'ARP')
    else if (activeProto === 'DROPS') list = list.filter((p) => p.dropped)

    // 2. Wireshark Filter Satri
    if (filterResult.isValid) {
      list = list.filter(filterResult.matcher)
    }

    return list
  }, [packets, activeProto, filterResult])

  // WebSocket real-vaqt paketlar oqimini tinglash
  useEffect(() => {
    let pending = false
    const scheduleUpdate = () => {
      if (!pending) {
        pending = true
        requestAnimationFrame(() => {
          pending = false
          setPackets([...packetsRef.current])
        })
      }
    }

    const off = on('ev:packet', (rawPkt: any) => {
      if (pausedRef.current) return

      const p = parseIncomingPacket(rawPkt, seqRef.current++, startTsRef.current, project.links)
      packetsRef.current.push(p)

      // Xotirani boshqarish: maksimal 2500 paket
      if (packetsRef.current.length > 2500) {
        packetsRef.current.splice(0, 500)
      }

      scheduleUpdate()
    })

    return () => {
      off()
    }
  }, [project.links])

  // Auto-scroll logic
  useEffect(() => {
    if (autoScroll && tableBodyRef.current && !isUserScrollingRef.current) {
      tableBodyRef.current.scrollTop = tableBodyRef.current.scrollHeight
    }
  }, [filteredPackets, autoScroll])

  // Scroll hodisasini aniqlash: foydalanuvchi yuqoriga sursa autoScrollni to'xtatmasdan nazorat qilish
  const handleScroll = useCallback(() => {
    if (!tableBodyRef.current) return
    const { scrollTop, scrollHeight, clientHeight } = tableBodyRef.current
    const isAtBottom = scrollHeight - scrollTop - clientHeight < 30
    if (!isAtBottom && autoScroll) {
      // foydalanuvchi yuqoriga chiqdi
    }
  }, [autoScroll])

  // Tozalash
  const handleClear = () => {
    packetsRef.current = []
    setPackets([])
    setSelectedPkt(null)
    startTsRef.current = Date.now() / 1000
    seqRef.current = 1
    toast("Paketlar buferi tozalandi", 'ok')
  }

  // PDU inspektorini ochish
  const handleOpenPDU = (pkt: LivePacket) => {
    openWin('pdu', `pkt_${pkt.no}_${pkt.ts}`, {
      arg: pkt.raw,
      w: 800,
      h: 580,
    })
  }

  // PCAP yuklab olish
  const handleExportPCAP = async () => {
    try {
      const dataToExport = filteredPackets.length > 0 ? filteredPackets.map((p) => p.raw) : packets.map((p) => p.raw)
      if (dataToExport.length === 0) {
        return toast("Eksport qilish uchun paketlar yo'q", 'warn')
      }

      const res = await fetch('/api/telemetry/pcap/export', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
          packets: dataToExport,
          filename: `netlab_live_${Date.now()}.pcap`,
        }),
      })

      if (!res.ok) throw new Error(await readApiError(res, "PCAP eksport qilib bo'lmadi"))
      const blob = await res.blob()
      const url = URL.createObjectURL(blob)
      const a = document.createElement('a')
      a.href = url
      a.download = `wireshark_capture_${Date.now()}.pcap`
      a.click()
      setTimeout(() => URL.revokeObjectURL(url), 2000)
      toast("Wireshark (.pcap) fayli muvaffaqiyatli yuklandi!", 'ok')
    } catch (e: unknown) {
      toast(`PCAP xatolik: ${formatApiError(e, "PCAP eksport qilib bo'lmadi")}`, 'error')
    }
  }

  // Qator rangini Wireshark uslubida aniqlash
  const getRowStyle = (p: LivePacket, isSelected: boolean) => {
    if (isSelected) {
      return 'bg-primary/20 border-l-4 border-l-primary font-medium text-foreground'
    }
    if (p.dropped) {
      return 'bg-red-500/10 hover:bg-red-500/20 text-red-400 border-l-2 border-l-red-500'
    }
    switch (p.proto) {
      case 'TCP':
      case 'HTTP':
      case 'HTTPS':
      case 'SSH':
      case 'BGP':
        return 'hover:bg-emerald-500/10 text-emerald-300/90'
      case 'UDP':
      case 'DNS':
      case 'DHCP':
      case 'NTP':
        return 'hover:bg-sky-500/10 text-sky-300/90'
      case 'ICMP':
        return 'hover:bg-amber-500/10 text-amber-300/90'
      case 'OSPF':
        return 'hover:bg-pink-500/10 text-pink-300/90'
      case 'ARP':
        return 'hover:bg-purple-500/10 text-purple-300/90'
      default:
        return 'hover:bg-accent/40 text-foreground/80'
    }
  }

  const heightClass = collapsed
    ? 'h-9'
    : expanded
    ? 'h-[520px]'
    : 'h-64'

  return (
    <section
      className={cn(
        'glass flex flex-col min-h-0 w-full overflow-hidden rounded-xl border border-border/60 shadow-lg transition-all duration-200',
        heightClass,
        className
      )}
    >
      {/* ─── 1. Yuqori Panel: Wireshark Display Filter va Chip Tugmalar ─── */}
      <div className="flex flex-wrap items-center gap-2 border-b border-border/50 bg-card/60 px-3 py-1.5 backdrop-blur">
        {/* Brend va Status */}
        <div className="flex items-center gap-1.5 font-semibold text-xs text-foreground">
          <Activity className="h-4 w-4 text-emerald-400 animate-pulse" />
          <span>Mini-Wireshark</span>
          <Badge variant="outline" className="h-5 px-1.5 text-[10px] font-mono border-emerald-500/30 text-emerald-400">
            {filteredPackets.length} / {packets.length}
          </Badge>
        </div>

        {/* Wireshark uslubidagi Display Filter Input satri */}
        {!collapsed && (
          <div className="flex-1 min-w-[240px] max-w-[460px] relative flex items-center">
            <Filter className={cn('absolute left-2.5 h-3.5 w-3.5', filterQuery ? (filterResult.isValid ? 'text-emerald-400' : 'text-red-400') : 'text-muted-foreground')} />
            <input
              type="text"
              value={filterQuery}
              onChange={(e) => setFilterQuery(e.target.value)}
              placeholder="Wireshark filtri: ip.addr == 10.0.1.10, tcp.port == 80, icmp, drop..."
              className={cn(
                'h-7 w-full rounded-md border pl-8 pr-7 font-mono text-[11px] placeholder:text-muted-foreground/60 focus:outline-none transition-colors',
                filterQuery
                  ? filterResult.isValid
                    ? 'border-emerald-500/60 bg-emerald-950/20 text-emerald-300 focus:border-emerald-400'
                    : 'border-red-500/60 bg-red-950/20 text-red-300 focus:border-red-400'
                  : 'border-border/60 bg-background/50 focus:border-primary/50'
              )}
            />
            {filterQuery && (
              <button
                onClick={() => setFilterQuery('')}
                className="absolute right-2 text-muted-foreground hover:text-foreground"
                title="Filtrni tozalash"
              >
                <X className="h-3.5 w-3.5" />
              </button>
            )}
          </div>
        )}

        {/* Wireshark Protokol Chip Tugmalari (Hammasi, TCP, UDP, ICMP, OSPF, ARP, Drops) */}
        {!collapsed && (
          <div className="flex items-center gap-1 overflow-x-auto py-0.5">
            <button
              onClick={() => setActiveProto('ALL')}
              className={cn(
                'flex items-center gap-1 rounded px-2 py-0.5 text-[11px] font-medium transition-all',
                activeProto === 'ALL'
                  ? 'bg-foreground text-background shadow-xs'
                  : 'bg-accent/40 text-muted-foreground hover:bg-accent hover:text-foreground'
              )}
            >
              Hammasi
              <span className="text-[9.5px] opacity-70">({stats.all})</span>
            </button>

            <button
              onClick={() => setActiveProto('TCP')}
              className={cn(
                'flex items-center gap-1 rounded px-2 py-0.5 text-[11px] font-medium transition-all',
                activeProto === 'TCP'
                  ? 'bg-emerald-500 text-white font-bold shadow-xs'
                  : 'text-emerald-400 hover:bg-emerald-500/15'
              )}
            >
              TCP
              <span className="text-[9.5px] opacity-80">({stats.tcp})</span>
            </button>

            <button
              onClick={() => setActiveProto('UDP')}
              className={cn(
                'flex items-center gap-1 rounded px-2 py-0.5 text-[11px] font-medium transition-all',
                activeProto === 'UDP'
                  ? 'bg-sky-500 text-white font-bold shadow-xs'
                  : 'text-sky-400 hover:bg-sky-500/15'
              )}
            >
              UDP
              <span className="text-[9.5px] opacity-80">({stats.udp})</span>
            </button>

            <button
              onClick={() => setActiveProto('ICMP')}
              className={cn(
                'flex items-center gap-1 rounded px-2 py-0.5 text-[11px] font-medium transition-all',
                activeProto === 'ICMP'
                  ? 'bg-amber-500 text-black font-bold shadow-xs'
                  : 'text-amber-400 hover:bg-amber-500/15'
              )}
            >
              ICMP
              <span className="text-[9.5px] opacity-80">({stats.icmp})</span>
            </button>

            <button
              onClick={() => setActiveProto('OSPF')}
              className={cn(
                'flex items-center gap-1 rounded px-2 py-0.5 text-[11px] font-medium transition-all',
                activeProto === 'OSPF'
                  ? 'bg-pink-500 text-white font-bold shadow-xs'
                  : 'text-pink-400 hover:bg-pink-500/15'
              )}
            >
              OSPF
              <span className="text-[9.5px] opacity-80">({stats.ospf})</span>
            </button>

            <button
              onClick={() => setActiveProto('ARP')}
              className={cn(
                'flex items-center gap-1 rounded px-2 py-0.5 text-[11px] font-medium transition-all',
                activeProto === 'ARP'
                  ? 'bg-purple-500 text-white font-bold shadow-xs'
                  : 'text-purple-400 hover:bg-purple-500/15'
              )}
            >
              ARP
              <span className="text-[9.5px] opacity-80">({stats.arp})</span>
            </button>

            <button
              onClick={() => setActiveProto('DROPS')}
              className={cn(
                'flex items-center gap-1 rounded px-2 py-0.5 text-[11px] font-medium transition-all',
                activeProto === 'DROPS'
                  ? 'bg-red-500 text-white font-bold shadow-xs'
                  : 'text-red-400 hover:bg-red-500/15'
              )}
            >
              <AlertTriangle className="h-3 w-3" />
              Drops
              <span className="text-[9.5px] opacity-80">({stats.drops})</span>
            </button>
          </div>
        )}

        <div className="flex-1" />

        {/* ─── Boshqaruv Tugmalari: Auto-Scroll, Pause, Clear, Export, Expand ─── */}
        <div className="flex items-center gap-1">
          {!collapsed && (
            <>
              {/* Vaqt ko'rsatish formati (Absolyut / Nisbiy delta) */}
              <Button
                size="xs"
                variant="ghost"
                className="h-6 text-[10px] px-1.5 text-muted-foreground hover:text-foreground"
                onClick={() => setViewTimeMode(viewTimeMode === 'abs' ? 'rel' : 'abs')}
                title="Vaqt formati: Absolyut soat yoki nisbiy soniya (+0.00s)"
              >
                {viewTimeMode === 'abs' ? 'Vaqt: Soat' : 'Vaqt: Δt'}
              </Button>

              {/* Auto-scroll tugmasi */}
              <Button
                size="xs"
                variant={autoScroll ? 'secondary' : 'ghost'}
                className={cn('h-6 gap-1 text-[11px]', autoScroll && 'text-emerald-400 font-semibold')}
                onClick={() => setAutoScroll(!autoScroll)}
                title="Auto-scroll: Yangi paketlar kelganda avtomatik pastga tushish"
              >
                <ArrowDown className={cn('h-3 w-3', autoScroll && 'animate-bounce')} />
                Auto-scroll
              </Button>

              {/* Pauza / Davom */}
              <Button
                size="xs"
                variant="ghost"
                className="h-6 gap-1 text-[11px]"
                onClick={() => setPaused(!paused)}
                title={paused ? "Oqimni davom ettirish" : "Jonli oqimni to'xtatib turish"}
              >
                {paused ? (
                  <>
                    <Play className="h-3 w-3 text-emerald-400 fill-emerald-400" />
                    <span>Davom</span>
                  </>
                ) : (
                  <>
                    <Pause className="h-3 w-3 text-amber-400" />
                    <span>Pauza</span>
                  </>
                )}
              </Button>

              {/* Tozalash */}
              <Button
                size="xs"
                variant="ghost"
                className="h-6 gap-1 text-[11px] text-muted-foreground hover:text-destructive"
                onClick={handleClear}
                title="Barcha paketlar ro'yxatini tozalash"
              >
                <Trash2 className="h-3 w-3" />
                <span>Tozalash</span>
              </Button>

              {/* Wireshark PCAP Yuklab olish */}
              <Button
                size="xs"
                variant="outline"
                className="h-6 gap-1 text-[10.5px] border-border/60 hover:border-emerald-500/50"
                onClick={handleExportPCAP}
                title="Barcha paketlarni toza binar Wireshark (.pcap) faylida yuklab olish"
              >
                <Download className="h-3 w-3 text-emerald-400" />
                <span>PCAP</span>
              </Button>

              {/* Balandlikni kengaytirish / kichraytirish */}
              <Button
                size="icon"
                variant="ghost"
                className="h-6 w-6 text-muted-foreground"
                onClick={() => setExpanded(!expanded)}
                title={expanded ? "Standart o'lchamga qaytarish" : "To'liq oynaga kengaytirish"}
              >
                {expanded ? <Minimize2 className="h-3.5 w-3.5" /> : <Maximize2 className="h-3.5 w-3.5" />}
              </Button>
            </>
          )}

          {/* Panelni ochish / yopish */}
          {onToggle && (
            <Button
              size="icon"
              variant="ghost"
              className="h-6 w-6 text-muted-foreground hover:text-foreground"
              onClick={onToggle}
              title={collapsed ? "Paneli kengaytirish" : "Paneli yashirish"}
            >
              {collapsed ? <ChevronUp className="h-4 w-4" /> : <ChevronDown className="h-4 w-4" />}
            </Button>
          )}

          {onClose && (
            <Button
              size="icon"
              variant="ghost"
              className="h-6 w-6 text-muted-foreground hover:text-destructive"
              onClick={onClose}
              title="Yopish"
            >
              <X className="h-4 w-4" />
            </Button>
          )}
        </div>
      </div>

      {/* ─── 2. Asosiy Paketlar Jadvali (Wireshark Jadvali) ─── */}
      {!collapsed && (
        <div className="flex flex-1 min-h-0 flex-col overflow-hidden bg-background/40 font-mono text-[11px]">
          {/* Ustun Sarlavhalari */}
          <div className="grid grid-cols-[56px_96px_150px_150px_72px_64px_1fr_40px] items-center border-b border-border/50 bg-muted/40 px-3 py-1 font-semibold text-muted-foreground select-none">
            <div>No.</div>
            <div>Vaqt</div>
            <div>Manba</div>
            <div>Qabul qiluvchi</div>
            <div>Protokol</div>
            <div>Hajm</div>
            <div>Ma'lumot (Info / Payload)</div>
            <div className="text-right">PDU</div>
          </div>

          {/* Paketlar Ro'yxati */}
          <div
            ref={tableBodyRef}
            onScroll={handleScroll}
            className="flex-1 min-h-0 overflow-y-auto overflow-x-hidden divide-y divide-border/20 select-text"
          >
            {filteredPackets.length === 0 ? (
              <div className="grid h-full place-items-center p-6 text-center text-muted-foreground">
                <div className="flex flex-col items-center gap-2">
                  <Activity className="h-8 w-8 opacity-30 text-emerald-400" />
                  <div className="text-xs font-sans">
                    {packets.length === 0
                      ? isRunning
                        ? "Paketlar kutilmoqda... (Tarmoqda trafik uzatilganda bu yerda paydo bo'ladi)"
                        : "Paketlar oqimini ko'rish uchun tarmoqni ishga tushiring (Play tugmasi)"
                      : "Filtrga mos keluvchi paket topilmadi."}
                  </div>
                </div>
              </div>
            ) : (
              filteredPackets.map((pkt) => {
                const isSelected = selectedPkt?.id === pkt.id
                return (
                  <div
                    key={pkt.id}
                    onClick={() => setSelectedPkt(pkt)}
                    onDoubleClick={() => handleOpenPDU(pkt)}
                    className={cn(
                      'grid grid-cols-[56px_96px_150px_150px_72px_64px_1fr_40px] items-center px-3 py-1 cursor-pointer transition-colors border-b border-border/10',
                      getRowStyle(pkt, isSelected)
                    )}
                    title="Bir marta bosish — tanlash; Ikki marta bosish — PDU Inspektorini ochish"
                  >
                    {/* No */}
                    <div className="font-mono text-muted-foreground/80">{pkt.no}</div>

                    {/* Vaqt */}
                    <div className="text-muted-foreground truncate" title={pkt.timeStr}>
                      {viewTimeMode === 'abs' ? pkt.timeStr : pkt.relTime}
                    </div>

                    {/* Manba */}
                    <div className="truncate font-semibold" title={pkt.src}>
                      {pkt.src}
                    </div>

                    {/* Qabul qiluvchi */}
                    <div className="truncate font-semibold" title={pkt.dst}>
                      {pkt.dst}
                    </div>

                    {/* Protokol */}
                    <div>
                      <span
                        className="inline-block rounded px-1.5 py-0.2 text-[10px] font-bold"
                        style={{
                          backgroundColor: `${PROTO_COLORS[pkt.proto] || PROTO_COLORS.other}25`,
                          color: PROTO_COLORS[pkt.proto] || PROTO_COLORS.other,
                        }}
                      >
                        {pkt.proto}
                      </span>
                    </div>

                    {/* Hajm */}
                    <div className="text-muted-foreground">{pkt.size} B</div>

                    {/* Ma'lumot */}
                    <div className="truncate pr-2 font-sans text-[11.5px]" title={pkt.summary}>
                      {pkt.dropped && (
                        <span className="mr-1 inline-flex items-center text-red-400 font-bold">
                          [DROP]
                        </span>
                      )}
                      <span>{pkt.summary}</span>
                    </div>

                    {/* PDU Inspektor Tugmasi */}
                    <div className="text-right">
                      <Button
                        size="icon"
                        variant="ghost"
                        className="h-5 w-5 opacity-60 hover:opacity-100 hover:text-primary"
                        onClick={(e) => {
                          e.stopPropagation()
                          handleOpenPDU(pkt)
                        }}
                        title="PDU inspektorida ochish"
                      >
                        <Layers className="h-3 w-3" />
                      </Button>
                    </div>
                  </div>
                )
              })
            )}
          </div>

          {/* ─── 3. Pastki Tanlangan Paket Tafsilotlari (Mini OSI Inspector Tray) ─── */}
          {selectedPkt && (
            <div className="border-t border-border/60 bg-card/90 px-3 py-1.5 flex items-center justify-between gap-4 font-sans text-xs backdrop-blur">
              <div className="flex items-center gap-3 truncate">
                <span className="font-mono font-bold text-primary">#{selectedPkt.no}</span>
                <span className="font-bold text-foreground">{selectedPkt.proto} Freym:</span>
                <span className="font-mono text-muted-foreground">{selectedPkt.src} → {selectedPkt.dst}</span>
                <span className="text-muted-foreground truncate italic">"{selectedPkt.summary}"</span>
              </div>

              <div className="flex items-center gap-2 shrink-0">
                <Button
                  size="xs"
                  variant="outline"
                  className="h-6 gap-1 bg-primary/10 text-primary border-primary/30 hover:bg-primary/20 text-[11px]"
                  onClick={() => handleOpenPDU(selectedPkt)}
                >
                  <Layers className="h-3.5 w-3.5" />
                  <span>PDU Inspektorini ochish</span>
                </Button>
                <Button
                  size="icon"
                  variant="ghost"
                  className="h-6 w-6 text-muted-foreground"
                  onClick={() => setSelectedPkt(null)}
                  title="Yopish"
                >
                  <X className="h-3 w-3" />
                </Button>
              </div>
            </div>
          )}
        </div>
      )}
    </section>
  )
}
