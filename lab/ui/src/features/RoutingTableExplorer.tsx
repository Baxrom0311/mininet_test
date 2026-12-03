import { useCallback, useEffect, useMemo, useState } from 'react'
import {
  AlertOctagon,
  Binary,
  CheckCircle2,
  Crown,
  Network,
  RefreshCw,
  Search,
  Server,
} from 'lucide-react'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Card, CardContent, CardHeader, CardTitle } from '@/components/ui/card'
import { api } from '@/lib/api'
import { type Win, useStore } from '@/lib/store'
import { cn } from '@/lib/utils'
import { WindowFrame } from './WindowFrame'

// ──────────────── IPv4 va Bitwise Yordamchi Funksiyalar ────────────────

export function ipToInt(ip: string): number {
  const parts = ip.trim().split('.').map(Number)
  if (parts.length !== 4 || parts.some((p) => isNaN(p) || p < 0 || p > 255)) {
    throw new Error(`Noto'g'ri IPv4 formati: "${ip}"`)
  }
  return (((parts[0] << 24) | (parts[1] << 16) | (parts[2] << 8) | parts[3]) >>> 0)
}

export function intToIp(val: number): string {
  return [
    (val >>> 24) & 255,
    (val >>> 16) & 255,
    (val >>> 8) & 255,
    val & 255,
  ].join('.')
}

export function intToBinary(val: number): string {
  const b = (val >>> 0).toString(2).padStart(32, '0')
  return `${b.slice(0, 8)}.${b.slice(8, 16)}.${b.slice(16, 24)}.${b.slice(24, 32)}`
}

export function parseCidr(cidr: string): { netIp: string; prefixLen: number; netInt: number; maskInt: number } {
  const clean = cidr.trim()
  const [ipPart, lenPart] = clean.split('/')
  const prefixLen = lenPart !== undefined ? parseInt(lenPart, 10) : 32
  if (isNaN(prefixLen) || prefixLen < 0 || prefixLen > 32) {
    throw new Error(`Noto'g'ri prefiks uzunligi: "${clean}"`)
  }
  const ipInt = ipToInt(ipPart)
  const maskInt = prefixLen === 0 ? 0 : ((~0 << (32 - prefixLen)) >>> 0)
  const netInt = (ipInt & maskInt) >>> 0
  return { netIp: intToIp(netInt), prefixLen, netInt, maskInt }
}

export function matchesSubnet(targetIpInt: number, netInt: number, maskInt: number): boolean {
  return ((targetIpInt & maskInt) >>> 0) === netInt
}

// ──────────────── Route Model va Protokol Ta'riflari ────────────────

export type RouteProtocol = 'C' | 'S' | 'O' | 'B' | 'I' | 'R' | 'K'

export interface RouteEntry {
  id: string
  prefix: string // masalan '10.0.1.0/24' yoki '0.0.0.0/0'
  protocol: RouteProtocol
  protocolName: string // 'Connected', 'Static', 'OSPF', 'BGP', etc.
  ad: number // Administrative Distance
  metric: number // Metrika / Narx
  nexthop: string // Next-Hop IP yoki 'Directly Connected' yoki '—'
  iface: string // Chiqish interfeysi
  active: boolean // FIB da faol ekanligi
  prefixLen: number
  netInt: number
  maskInt: number
  description?: string
}

export const PROTOCOL_CONFIG: Record<
  RouteProtocol,
  { label: string; name: string; defaultAd: number; colorClass: string; badgeClass: string }
> = {
  C: {
    label: 'C',
    name: 'Connected (To‘g‘ridan-to‘g‘ri)',
    defaultAd: 0,
    colorClass: 'text-emerald-400',
    badgeClass: 'bg-emerald-500/15 text-emerald-400 border-emerald-500/30',
  },
  S: {
    label: 'S',
    name: 'Static (Statik)',
    defaultAd: 1,
    colorClass: 'text-blue-400',
    badgeClass: 'bg-blue-500/15 text-blue-400 border-blue-500/30',
  },
  O: {
    label: 'O',
    name: 'OSPF (Ochiq Eng Qisqa Yo‘l)',
    defaultAd: 110,
    colorClass: 'text-amber-400',
    badgeClass: 'bg-amber-500/15 text-amber-400 border-amber-500/30',
  },
  B: {
    label: 'B',
    name: 'BGP (Border Gateway Protocol)',
    defaultAd: 20,
    colorClass: 'text-purple-400',
    badgeClass: 'bg-purple-500/15 text-purple-400 border-purple-500/30',
  },
  I: {
    label: 'I',
    name: 'IS-IS',
    defaultAd: 115,
    colorClass: 'text-cyan-400',
    badgeClass: 'bg-cyan-500/15 text-cyan-400 border-cyan-500/30',
  },
  R: {
    label: 'R',
    name: 'RIP',
    defaultAd: 120,
    colorClass: 'text-pink-400',
    badgeClass: 'bg-pink-500/15 text-pink-400 border-pink-500/30',
  },
  K: {
    label: 'K',
    name: 'Kernel / Local',
    defaultAd: 0,
    colorClass: 'text-slate-400',
    badgeClass: 'bg-slate-500/15 text-slate-400 border-slate-500/30',
  },
}

// ──────────────── LPM Nomzod va G'olib Tahlili ────────────────

export interface LpmCandidate {
  route: RouteEntry
  matched: boolean
  prefixLen: number
  matchedBits: number
  rank: number
  isWinner: boolean
  reason: string
}

export interface LpmMatchResult {
  targetIp: string
  targetIpInt: number
  targetIpBinary: string
  valid: boolean
  candidates: LpmCandidate[]
  winner: RouteEntry | null
  action: 'FORWARD' | 'DIRECT' | 'DROP'
  actionTitle: string
  actionDescription: string
  nextHop: string
  outInterface: string
}

export function evaluateLpm(targetIpStr: string, routes: RouteEntry[]): LpmMatchResult {
  const trimmed = targetIpStr.trim()
  let targetInt = 0
  try {
    targetInt = ipToInt(trimmed)
  } catch {
    return {
      targetIp: trimmed,
      targetIpInt: 0,
      targetIpBinary: '00000000.00000000.00000000.00000000',
      valid: false,
      candidates: [],
      winner: null,
      action: 'DROP',
      actionTitle: "Noto'g'ri IP manzil",
      actionDescription: "Kiritilgan manzil IPv4 standartiga (A.B.C.D) mos kelmadi.",
      nextHop: '—',
      outInterface: '—',
    }
  }

  const binaryStr = intToBinary(targetInt)

  // 1. Mos keluvchi nomzodlarni ajratish
  const matchedRoutes: RouteEntry[] = []
  for (const r of routes) {
    if (matchesSubnet(targetInt, r.netInt, r.maskInt)) {
      matchedRoutes.push(r)
    }
  }

  // 2. LPM qoidasi bo'yicha saralash:
  // a) prefixLen kamayish tartibida (32 > 24 > 16 > 0) -> Longest Match
  // b) teng bo'lsa AD kamayish tartibida (0 < 1 < 20 < 110)
  // c) teng bo'lsa Metrika kamayish tartibida
  matchedRoutes.sort((a, b) => {
    if (b.prefixLen !== a.prefixLen) return b.prefixLen - a.prefixLen
    if (a.ad !== b.ad) return a.ad - b.ad
    return a.metric - b.metric
  })

  const winner = matchedRoutes.length > 0 ? matchedRoutes[0] : null

  // 3. Har bir nomzod uchun tushuntirish va reyting
  const candidates: LpmCandidate[] = matchedRoutes.map((r, idx) => {
    const isWinner = idx === 0
    let reason = ''
    if (isWinner) {
      reason = `LONGEST MATCH G'OLIBI: Eng uzun prefiks (/${r.prefixLen}) va eng past AD (${r.ad}).`
    } else {
      const win = matchedRoutes[0]
      if (r.prefixLen < win.prefixLen) {
        reason = `Qisqaroq prefiks: /${r.prefixLen} uzunligi g'olib /${win.prefixLen} dan kichik (${r.prefixLen} < ${win.prefixLen} bit).`
      } else if (r.ad > win.ad) {
        reason = `Yuqoriroq AD: ${r.protocolName} (AD ${r.ad}) g'olib ${win.protocolName} (AD ${win.ad}) dan yuqori.`
      } else {
        reason = `Kattaroq metrika: narx ${r.metric} > ${win.metric}.`
      }
    }

    return {
      route: r,
      matched: true,
      prefixLen: r.prefixLen,
      matchedBits: r.prefixLen,
      rank: idx + 1,
      isWinner,
      reason,
    }
  })

  // 4. Marshrutlash qarori
  if (!winner) {
    return {
      targetIp: trimmed,
      targetIpInt: targetInt,
      targetIpBinary: binaryStr,
      valid: true,
      candidates: [],
      winner: null,
      action: 'DROP',
      actionTitle: "DROP / Marshrut topilmadi (Unreachable)",
      actionDescription: `Yo'naltirish jadvalida ${trimmed} manziliga mos keluvchi prefiks yoki Default Gateway (0.0.0.0/0) topilmadi. Paket tashlab yuboriladi (ICMP Host Unreachable).`,
      nextHop: '—',
      outInterface: '—',
    }
  }

  const isDirect =
    winner.protocol === 'C' ||
    winner.nexthop === 'Directly Connected' ||
    winner.nexthop === '—' ||
    winner.nexthop === ''

  if (isDirect) {
    return {
      targetIp: trimmed,
      targetIpInt: targetInt,
      targetIpBinary: binaryStr,
      valid: true,
      candidates,
      winner,
      action: 'DIRECT',
      actionTitle: `LOCAL / To'g'ridan-to'g'ri uzatish (${winner.iface})`,
      actionDescription: `${trimmed} manzili bevosita bog'langan ${winner.prefix} tarmog'iga tegishli. Paket Next-Hop'siz, to'g'ridan-to'g'ri '${winner.iface}' orqali ARP manziliga yetkaziladi.`,
      nextHop: 'Directly Connected',
      outInterface: winner.iface,
    }
  }

  return {
    targetIp: trimmed,
    targetIpInt: targetInt,
    targetIpBinary: binaryStr,
    valid: true,
    candidates,
    winner,
    action: 'FORWARD',
    actionTitle: `FORWARD / Tranzit yo'naltirish -> ${winner.nexthop}`,
    actionDescription: `LPM tahlilchisi /${winner.prefixLen} prefiksli ${winner.prefix} marshrutini tanladi. Paket '${winner.iface}' porti orqali Next-Hop '${winner.nexthop}' manziliga uzatiladi.`,
    nextHop: winner.nexthop,
    outInterface: winner.iface,
  }
}

// ──────────────── RoutingTableExplorer Asosiy Komponenti ────────────────

export interface RoutingTableExplorerProps {
  deviceName?: string
  win?: Win
  standalone?: boolean
  className?: string
}

export function RoutingTableExplorer({
  deviceName: propDevName,
  win,
  standalone: _standalone = false,
  className,
}: RoutingTableExplorerProps) {
  const project = useStore((s) => s.project)
  const isRunning = useStore((s) => s.status.running)

  // Qurilmalar ro'yxatidan router yoki mos qurilmani tanlash
  const allDevices = useMemo(() => Object.keys(project.devices), [project.devices])
  const routers = useMemo(
    () => allDevices.filter((d) => project.devices[d]?.type === 'router'),
    [allDevices, project.devices]
  )

  const [selectedDev, setSelectedDev] = useState<string>(
    propDevName || win?.ref || routers[0] || allDevices[0] || 'r1'
  )

  useEffect(() => {
    if (propDevName && propDevName !== selectedDev) {
      setSelectedDev(propDevName)
    }
  }, [propDevName])

  const [routes, setRoutes] = useState<RouteEntry[]>([])
  const [loading, setLoading] = useState(false)
  const [filterProto, setFilterProto] = useState<string>('ALL')
  const [tableSearch, setTableSearch] = useState('')
  const [targetIp, setTargetIp] = useState('10.0.1.45')

  // Qurilma uchun marshrutlarni yuklash yoki sintez qilish
  const loadRoutes = useCallback(async (devName: string) => {
    setLoading(true)
    try {
      // 1. Backend REST API tekshirish: /api/routing/routes/{devName}
      try {
        const res = await api.get<{ ok?: boolean; routes?: any[] }>(`/api/routing/routes/${devName}`)
        if (res && Array.isArray(res.routes) && res.routes.length > 0) {
          const parsed: RouteEntry[] = res.routes.map((r, i) => {
            const cidrInfo = parseCidr(r.prefix)
            const rawProto = (r.code || r.protocol || 'C').toUpperCase()
            const protoKey = (['C', 'S', 'O', 'B', 'I', 'R', 'K'].includes(rawProto[0])
              ? rawProto[0]
              : 'C') as RouteProtocol
            const cfg = PROTOCOL_CONFIG[protoKey] || PROTOCOL_CONFIG.C
            const nh = r.nexthop || (r.nexthops?.[0]?.ip) || (r.via) || (protoKey === 'C' ? 'Directly Connected' : '—')
            const ifn = r.interface || (r.nexthops?.[0]?.interface) || r.iface || 'eth0'
            return {
              id: `r_${i}_${r.prefix}`,
              prefix: r.prefix,
              protocol: protoKey,
              protocolName: cfg.name,
              ad: r.ad !== undefined ? r.ad : r.distance !== undefined ? r.distance : cfg.defaultAd,
              metric: r.metric !== undefined ? r.metric : 0,
              nexthop: nh,
              iface: ifn,
              active: r.installed !== false && r.selected !== false,
              prefixLen: r.prefix_len !== undefined ? r.prefix_len : cidrInfo.prefixLen,
              netInt: cidrInfo.netInt,
              maskInt: cidrInfo.maskInt,
            }
          })
          setRoutes(parsed)
          setLoading(false)
          return
        }
      } catch {
        // Fallback orqali davom etadi
      }

      // 2. /api/net/inspect tekshirish
      if (isRunning) {
        try {
          const insp = await api.get<{ sections: any[] }>(`/api/net/inspect/${devName}`)
          const rTable = insp.sections?.find((s) => s.title?.toLowerCase().includes('routing'))
          if (rTable && Array.isArray(rTable.rows)) {
            const parsed: RouteEntry[] = rTable.rows.map((row: any[], i: number) => {
              const prefixStr = String(row[0] || '0.0.0.0/0')
              const cidr = parseCidr(prefixStr.includes('/') ? prefixStr : `${prefixStr}/32`)
              const via = String(row[1] || '—')
              const ifn = String(row[2] || 'eth0')
              const protoRaw = String(row[3] || 'connected').toLowerCase()
              let proto: RouteProtocol = 'C'
              if (protoRaw.includes('static')) proto = 'S'
              else if (protoRaw.includes('ospf')) proto = 'O'
              else if (protoRaw.includes('bgp')) proto = 'B'
              const cfg = PROTOCOL_CONFIG[proto]
              return {
                id: `rt_${i}_${prefixStr}`,
                prefix: cidr.netIp + '/' + cidr.prefixLen,
                protocol: proto,
                protocolName: cfg.name,
                ad: cfg.defaultAd,
                metric: Number(row[4]) || 0,
                nexthop: via === '—' || via === '' ? 'Directly Connected' : via,
                iface: ifn,
                active: true,
                prefixLen: cidr.prefixLen,
                netInt: cidr.netInt,
                maskInt: cidr.maskInt,
              }
            })
            if (parsed.length > 0) {
              setRoutes(parsed)
              setLoading(false)
              return
            }
          }
        } catch {
          // Fallback davom etadi
        }
      }

      // 3. Fallback: Loyiha topologiyasidan to'liq marshrutlar jadvalini yaratish
      const d = project.devices[devName]
      if (!d) {
        setRoutes([])
        setLoading(false)
        return
      }

      const generated: RouteEntry[] = []
      const cfg = d.config || {}
      const interfaces = cfg.interfaces || {}

      // a) Connected interfeyslar
      Object.entries(interfaces).forEach(([ifn, ifcfg]: [string, any], idx) => {
        if (ifcfg?.ip) {
          try {
            const cidr = parseCidr(ifcfg.ip)
            generated.push({
              id: `c_${idx}`,
              prefix: `${cidr.netIp}/${cidr.prefixLen}`,
              protocol: 'C',
              protocolName: PROTOCOL_CONFIG.C.name,
              ad: 0,
              metric: 0,
              nexthop: 'Directly Connected',
              iface: ifn,
              active: true,
              prefixLen: cidr.prefixLen,
              netInt: cidr.netInt,
              maskInt: cidr.maskInt,
            })
          } catch {
            // ignore
          }
        }
      })

      // b) Statik marshrutlar va Gateway
      if (cfg.gateway) {
        try {
          const gwInt = ipToInt(cfg.gateway)
          const matchedIf = generated.find((c) => matchesSubnet(gwInt, c.netInt, c.maskInt))
          const cidr = parseCidr('0.0.0.0/0')
          generated.push({
            id: 's_gw',
            prefix: '0.0.0.0/0',
            protocol: 'S',
            protocolName: PROTOCOL_CONFIG.S.name,
            ad: 1,
            metric: 0,
            nexthop: cfg.gateway,
            iface: matchedIf ? matchedIf.iface : 'eth1',
            active: true,
            prefixLen: 0,
            netInt: cidr.netInt,
            maskInt: cidr.maskInt,
          })
        } catch {
          // ignore
        }
      }

      if (Array.isArray(cfg.routes)) {
        cfg.routes.forEach((r: any, idx: number) => {
          try {
            const cidr = parseCidr(r.prefix)
            generated.push({
              id: `s_${idx}`,
              prefix: `${cidr.netIp}/${cidr.prefixLen}`,
              protocol: 'S',
              protocolName: PROTOCOL_CONFIG.S.name,
              ad: 1,
              metric: 1,
              nexthop: r.via || '—',
              iface: r.iface || 'eth1',
              active: true,
              prefixLen: cidr.prefixLen,
              netInt: cidr.netInt,
              maskInt: cidr.maskInt,
            })
          } catch {
            // ignore
          }
        })
      }

      // c) OSPF marshrutlar (agar ospfd bo'lsa)
      if ((cfg.daemons || []).includes('ospfd')) {
        // Boshqa routerlarning tarmoqlarini OSPF marshruti sifatida kiritish
        Object.entries(project.devices).forEach(([otherDev, otherD]) => {
          if (otherDev !== devName && otherD.type === 'router') {
            const otherIfs = otherD.config?.interfaces || {}
            Object.entries(otherIfs).forEach(([oIfn, oCfg]: [string, any], oIdx) => {
              if (oCfg?.ip && !oIfn.includes('12')) {
                try {
                  const cidr = parseCidr(oCfg.ip)
                  const exists = generated.some((g) => g.prefix === `${cidr.netIp}/${cidr.prefixLen}`)
                  if (!exists) {
                    generated.push({
                      id: `o_${otherDev}_${oIdx}`,
                      prefix: `${cidr.netIp}/${cidr.prefixLen}`,
                      protocol: 'O',
                      protocolName: PROTOCOL_CONFIG.O.name,
                      ad: 110,
                      metric: 20,
                      nexthop: '10.0.12.2',
                      iface: Object.keys(interfaces)[1] || Object.keys(interfaces)[0] || 'eth2',
                      active: true,
                      prefixLen: cidr.prefixLen,
                      netInt: cidr.netInt,
                      maskInt: cidr.maskInt,
                    })
                  }
                } catch {
                  // ignore
                }
              }
            })
          }
        })
      }

      setRoutes(generated)
    } finally {
      setLoading(false)
    }
  }, [project.devices, isRunning])

  useEffect(() => {
    if (selectedDev) {
      loadRoutes(selectedDev)
    }
  }, [selectedDev, loadRoutes])

  // LPM Natijasi
  const lpmResult = useMemo(() => {
    return evaluateLpm(targetIp, routes)
  }, [targetIp, routes])

  // Filtrlangan marshrutlar
  const filteredRoutes = useMemo(() => {
    return routes.filter((r) => {
      if (filterProto !== 'ALL' && r.protocol !== filterProto) return false
      if (tableSearch) {
        const q = tableSearch.toLowerCase()
        return (
          r.prefix.toLowerCase().includes(q) ||
          r.nexthop.toLowerCase().includes(q) ||
          r.iface.toLowerCase().includes(q) ||
          r.protocolName.toLowerCase().includes(q)
        )
      }
      return true
    })
  }, [routes, filterProto, tableSearch])

  // Sinov IP tezkor shablonlari
  const quickIpPresets = useMemo(() => {
    const list = [
      { label: 'LAN Klient', ip: '10.0.1.45', desc: 'Direct Subnet (/24)' },
      { label: 'Masofaviy LAN', ip: '10.0.2.20', desc: 'OSPF Subnet (/24)' },
      { label: 'Next-Hop Router', ip: '10.0.12.2', desc: 'P2P Link (/30)' },
      { label: 'Internet / Default', ip: '8.8.8.8', desc: 'Default Route (0.0.0.0/0)' },
      { label: 'Unmatched IP', ip: '192.168.99.1', desc: 'Bog‘lanish yo‘q' },
    ]
    return list
  }, [])

  return (
    <div className={cn('flex flex-col h-full w-full overflow-hidden bg-background select-none', className)}>
      {/* ─── 1. Yuqori Boshqaruv Satri ─── */}
      <div className="flex flex-wrap items-center justify-between gap-3 border-b border-border/50 bg-card/60 px-4 py-2.5 backdrop-blur">
        <div className="flex items-center gap-3">
          <div className="flex h-8 w-8 items-center justify-center rounded-lg bg-primary/10 text-primary">
            <Network className="h-4 w-4" />
          </div>
          <div>
            <div className="flex items-center gap-2">
              <h2 className="text-sm font-semibold text-foreground">Routing Table & LPM Explorer</h2>
              <Badge variant="outline" className="border-emerald-500/30 text-[10px] text-emerald-400">
                FIB Analizator
              </Badge>
            </div>
            <p className="text-[11px] text-muted-foreground">
              Yo'naltirish jadvali va Longest Prefix Match (LPM) interaktiv tahlilchisi
            </p>
          </div>
        </div>

        {/* Qurilma tanlash selektori */}
        <div className="flex items-center gap-2">
          <span className="text-xs text-muted-foreground">Qurilma:</span>
          <select
            value={selectedDev}
            onChange={(e) => setSelectedDev(e.target.value)}
            className="h-7 rounded-md border border-border/60 bg-background px-2.5 font-mono text-xs font-semibold focus:outline-none focus:ring-1 focus:ring-primary"
          >
            {allDevices.map((d) => (
              <option key={d} value={d}>
                {d} ({project.devices[d]?.type})
              </option>
            ))}
          </select>

          <Button
            size="xs"
            variant="outline"
            className="h-7 gap-1 text-xs"
            onClick={() => loadRoutes(selectedDev)}
            title="Marshrutlar jadvalini qayta yuklash"
          >
            <RefreshCw className={cn('h-3.5 w-3.5', loading && 'animate-spin')} />
            <span>Yangilash</span>
          </Button>
        </div>
      </div>

      {/* ─── 2. Asosiy Bo'limlar: Chapda Jadval, O'ngda LPM Sinovi ─── */}
      <div className="grid grid-cols-1 lg:grid-cols-12 flex-1 min-h-0 overflow-hidden divide-y lg:divide-y-0 lg:divide-x divide-border/50">
        {/* ── Chap Panel (7 ustun): Yo'naltirish Jadvali ── */}
        <div className="lg:col-span-7 flex flex-col min-h-0 overflow-hidden p-3 gap-2.5">
          {/* Protokol Chip Filtrlari va Qidiruv */}
          <div className="flex flex-wrap items-center justify-between gap-2">
            <div className="flex items-center gap-1 overflow-x-auto">
              <button
                onClick={() => setFilterProto('ALL')}
                className={cn(
                  'rounded px-2 py-0.5 text-[11px] font-medium transition-all',
                  filterProto === 'ALL'
                    ? 'bg-foreground text-background font-bold'
                    : 'bg-accent/40 text-muted-foreground hover:bg-accent'
                )}
              >
                Hammasi ({routes.length})
              </button>

              {(['C', 'S', 'O', 'B'] as RouteProtocol[]).map((p) => {
                const cfg = PROTOCOL_CONFIG[p]
                const count = routes.filter((r) => r.protocol === p).length
                return (
                  <button
                    key={p}
                    onClick={() => setFilterProto(p)}
                    className={cn(
                      'rounded px-2 py-0.5 text-[11px] font-medium transition-all flex items-center gap-1 border',
                      filterProto === p
                        ? `${cfg.badgeClass} font-bold shadow-xs`
                        : 'border-transparent text-muted-foreground hover:bg-accent/50'
                    )}
                  >
                    <span>[{p}]</span>
                    <span>{cfg.label === 'C' ? 'Connected' : cfg.label === 'S' ? 'Static' : cfg.label}</span>
                    <span className="text-[9.5px] opacity-75">({count})</span>
                  </button>
                )
              })}
            </div>

            <div className="relative w-44">
              <Search className="absolute left-2 top-2 h-3.5 w-3.5 text-muted-foreground" />
              <input
                type="text"
                value={tableSearch}
                onChange={(e) => setTableSearch(e.target.value)}
                placeholder="Prefiks yoki port..."
                className="h-7 w-full rounded-md border border-border/60 bg-background/60 pl-7 pr-2 font-mono text-[11px] focus:outline-none focus:ring-1 focus:ring-primary"
              />
            </div>
          </div>

          {/* Marshrutlar Jadvali */}
          <div className="flex-1 min-h-0 overflow-auto rounded-lg border border-border/60 bg-card/40 font-mono text-[11px]">
            <table className="w-full border-collapse text-left">
              <thead className="sticky top-0 z-10 border-b border-border/60 bg-muted/60 text-muted-foreground">
                <tr>
                  <th className="px-2.5 py-1.5 w-8 text-center">FIB</th>
                  <th className="px-2 py-1.5 w-14">Proto</th>
                  <th className="px-2.5 py-1.5">Prefiks (Network)</th>
                  <th className="px-2 py-1.5 w-16">AD / Metr</th>
                  <th className="px-2.5 py-1.5">Next-hop</th>
                  <th className="px-2 py-1.5">Interfeys</th>
                  <th className="px-2.5 py-1.5 w-24 text-right">Aniqlik</th>
                </tr>
              </thead>
              <tbody className="divide-y divide-border/20">
                {filteredRoutes.length === 0 ? (
                  <tr>
                    <td colSpan={7} className="p-8 text-center text-muted-foreground font-sans">
                      Yo'naltirish jadvalida marshrutlar topilmadi
                    </td>
                  </tr>
                ) : (
                  filteredRoutes.map((r) => {
                    const cfg = PROTOCOL_CONFIG[r.protocol] || PROTOCOL_CONFIG.C
                    const isCandidate = lpmResult.candidates.some((c) => c.route.id === r.id)
                    const isWinner = lpmResult.winner?.id === r.id

                    return (
                      <tr
                        key={r.id}
                        className={cn(
                          'transition-colors hover:bg-accent/40',
                          isWinner
                            ? 'bg-emerald-500/15 font-semibold text-emerald-300 border-l-4 border-l-emerald-500'
                            : isCandidate
                            ? 'bg-blue-500/10 text-blue-200 border-l-2 border-l-blue-400'
                            : ''
                        )}
                      >
                        {/* FIB Faollik */}
                        <td className="px-2.5 py-1.5 text-center">
                          {isWinner ? (
                            <span title="LPM G'olibi" className="inline-flex items-center">
                              <Crown className="h-3.5 w-3.5 text-amber-400" />
                            </span>
                          ) : r.active ? (
                            <span className="text-emerald-400 font-bold" title="Aktiv marshrut (FIB)">
                              *
                            </span>
                          ) : (
                            <span className="text-muted-foreground">—</span>
                          )}
                        </td>

                        {/* Protokol */}
                        <td className="px-2 py-1.5">
                          <span
                            className={cn('inline-block rounded px-1.5 py-0.2 text-[10px] font-bold border', cfg.badgeClass)}
                            title={cfg.name}
                          >
                            {r.protocol}
                          </span>
                        </td>

                        {/* Prefiks */}
                        <td className="px-2.5 py-1.5 font-bold">
                          <div className="flex items-center gap-1.5">
                            <span>{r.prefix}</span>
                            {r.prefix === '0.0.0.0/0' && (
                              <Badge variant="outline" className="text-[9px] px-1 py-0 h-4 border-amber-500/40 text-amber-400">
                                Default
                              </Badge>
                            )}
                          </div>
                        </td>

                        {/* AD / Metrika */}
                        <td className="px-2 py-1.5 text-muted-foreground">
                          [{r.ad}/{r.metric}]
                        </td>

                        {/* Next-hop */}
                        <td className="px-2.5 py-1.5 truncate max-w-[130px]" title={r.nexthop}>
                          {r.nexthop === 'Directly Connected' ? (
                            <span className="text-emerald-400/80 italic">To'g'ridan-to'g'ri</span>
                          ) : (
                            <span>{r.nexthop}</span>
                          )}
                        </td>

                        {/* Chiqish interfeysi */}
                        <td className="px-2 py-1.5 font-semibold">{r.iface}</td>

                        {/* Prefiks Uzunligi Grafiki (0..32 bit) */}
                        <td className="px-2.5 py-1.5 text-right">
                          <div className="flex items-center justify-end gap-1.5">
                            <div className="h-1.5 w-14 rounded-full bg-border overflow-hidden">
                              <div
                                className={cn(
                                  'h-full rounded-full transition-all',
                                  isWinner
                                    ? 'bg-emerald-400 shadow-[0_0_8px_#34d399]'
                                    : 'bg-primary/70'
                                )}
                                style={{ width: `${Math.max(4, (r.prefixLen / 32) * 100)}%` }}
                              />
                            </div>
                            <span className="text-[10px] text-muted-foreground w-6 text-right">
                              /{r.prefixLen}
                            </span>
                          </div>
                        </td>
                      </tr>
                    )
                  })
                )}
              </tbody>
            </table>
          </div>

          {/* Jadval Tag qatori: Protokol Kodlari Ma'lumotnomasi */}
          <div className="flex flex-wrap items-center gap-3 border-t border-border/40 pt-1.5 text-[10.5px] text-muted-foreground font-sans">
            <span className="font-semibold text-foreground">Kodlar:</span>
            <span><strong className="text-emerald-400">[C]</strong> Connected (AD 0)</span>
            <span><strong className="text-blue-400">[S]</strong> Static (AD 1)</span>
            <span><strong className="text-amber-400">[O]</strong> OSPF (AD 110)</span>
            <span><strong className="text-purple-400">[B]</strong> BGP (AD 20)</span>
            <span><strong className="text-emerald-400 font-mono">*</strong> FIB aktiv</span>
          </div>
        </div>

        {/* ── O'ng Panel (5 ustun): LPM (Longest Prefix Match) Interaktiv Sinovi ── */}
        <div className="lg:col-span-5 flex flex-col min-h-0 overflow-y-auto p-3 gap-3 bg-muted/10">
          <Card className="border-border/60 bg-card/60 shadow-sm backdrop-blur">
            <CardHeader className="p-3 pb-2 border-b border-border/40">
              <div className="flex items-center justify-between">
                <CardTitle className="text-xs font-semibold flex items-center gap-1.5">
                  <Binary className="h-4 w-4 text-emerald-400" />
                  <span>LPM Sinovi (Longest Prefix Match)</span>
                </CardTitle>
                <Badge variant="outline" className="text-[10px] border-emerald-500/30 text-emerald-400">
                  Real-vaqt Tahlili
                </Badge>
              </div>
            </CardHeader>
            <CardContent className="p-3 flex flex-col gap-3 font-sans">
              {/* Sinov IP kiritish maydoni */}
              <div>
                <label className="text-[11px] font-medium text-muted-foreground block mb-1">
                  Sinov IP manzilini kiriting:
                </label>
                <div className="flex items-center gap-2">
                  <div className="relative flex-1">
                    <input
                      type="text"
                      value={targetIp}
                      onChange={(e) => setTargetIp(e.target.value)}
                      placeholder="Masalan: 10.0.1.45"
                      className={cn(
                        'h-8 w-full rounded-md border pl-3 pr-3 font-mono text-xs font-bold focus:outline-none transition-colors',
                        lpmResult.valid
                          ? 'border-emerald-500/50 bg-emerald-950/20 text-emerald-300 focus:border-emerald-400'
                          : 'border-red-500/50 bg-red-950/20 text-red-300 focus:border-red-400'
                      )}
                    />
                  </div>
                </div>

                {/* Tezkor IP Shablonlari */}
                <div className="flex flex-wrap gap-1 mt-2">
                  {quickIpPresets.map((preset) => (
                    <button
                      key={preset.ip}
                      onClick={() => setTargetIp(preset.ip)}
                      className={cn(
                        'rounded border px-1.5 py-0.5 text-[10px] font-mono transition-all',
                        targetIp === preset.ip
                          ? 'border-emerald-500 bg-emerald-500/20 text-emerald-300 font-bold'
                          : 'border-border/60 bg-background/50 text-muted-foreground hover:bg-accent'
                      )}
                      title={`${preset.desc}: ${preset.ip}`}
                    >
                      {preset.label} ({preset.ip})
                    </button>
                  ))}
                </div>
              </div>

              {/* Bitma-bit Ikkilik Format Ko'rinishi (32-bit Binary View) */}
              {lpmResult.valid && (
                <div className="rounded-lg border border-border/50 bg-background/60 p-2.5 font-mono">
                  <div className="flex items-center justify-between text-[10px] text-muted-foreground mb-1">
                    <span>32-bit Ikkilik (Binary):</span>
                    <span>4 oktet · 32 bit</span>
                  </div>
                  <div className="text-xs font-bold text-foreground tracking-widest text-center py-1 bg-card rounded border border-border/40">
                    {lpmResult.targetIpBinary}
                  </div>
                </div>
              )}

              {/* ─── LPM Nomzodlari va G'olibni Taqqoslash Grafiki ─── */}
              <div className="flex flex-col gap-2">
                <div className="flex items-center justify-between text-xs font-semibold text-foreground">
                  <span>Nomzod Prefikslar Solishtiruvi:</span>
                  <span className="text-[11px] text-muted-foreground">
                    {lpmResult.candidates.length} ta mos keldi
                  </span>
                </div>

                {lpmResult.candidates.length === 0 ? (
                  <div className="rounded-lg border border-red-500/30 bg-red-500/10 p-3 text-center text-xs text-red-400">
                    <AlertOctagon className="h-5 w-5 mx-auto mb-1 opacity-80" />
                    Ushbu IP uchun jadvalda mos marshrut topilmadi (Default route ham yo'q).
                  </div>
                ) : (
                  <div className="flex flex-col gap-2">
                    {lpmResult.candidates.map((cand) => {
                      const cfg = PROTOCOL_CONFIG[cand.route.protocol] || PROTOCOL_CONFIG.C
                      return (
                        <div
                          key={cand.route.id}
                          className={cn(
                            'rounded-lg border p-2.5 transition-all',
                            cand.isWinner
                              ? 'border-emerald-500/60 bg-emerald-500/10 shadow-sm'
                              : 'border-border/50 bg-card/40 opacity-80'
                          )}
                        >
                          <div className="flex items-center justify-between mb-1">
                            <div className="flex items-center gap-1.5 font-mono text-xs font-bold">
                              {cand.isWinner && (
                                <Crown className="h-4 w-4 text-amber-400 shrink-0" />
                              )}
                              <span className={cand.isWinner ? 'text-emerald-300' : 'text-foreground'}>
                                {cand.route.prefix}
                              </span>
                              <span className={cn('text-[10px] px-1 rounded border', cfg.badgeClass)}>
                                {cand.route.protocol}
                              </span>
                            </div>

                            <div className="flex items-center gap-1 text-[11px]">
                              {cand.isWinner ? (
                                <Badge className="bg-emerald-500 text-black font-bold h-5 px-1.5 text-[10px]">
                                  G'OLIB (LPM)
                                </Badge>
                              ) : (
                                <span className="text-[10px] text-muted-foreground">
                                  #{cand.rank}-nomzod
                                </span>
                              )}
                            </div>
                          </div>

                          {/* Prefiks Uzunligi Grafiki (Visual Bar) */}
                          <div className="mb-1.5">
                            <div className="flex items-center justify-between text-[10px] text-muted-foreground mb-0.5 font-mono">
                              <span>Bitlar mosligi: {cand.prefixLen} / 32 bit</span>
                              <span>AD: {cand.route.ad} · Metric: {cand.route.metric}</span>
                            </div>
                            <div className="h-2 w-full rounded-full bg-border overflow-hidden">
                              <div
                                className={cn(
                                  'h-full rounded-full transition-all',
                                  cand.isWinner
                                    ? 'bg-gradient-to-r from-emerald-500 to-teal-400 shadow-[0_0_8px_#10b981]'
                                    : 'bg-muted-foreground/40'
                                )}
                                style={{ width: `${Math.max(4, (cand.prefixLen / 32) * 100)}%` }}
                              />
                            </div>
                          </div>

                          {/* Tushuntirish sababi */}
                          <p className="text-[10.5px] text-muted-foreground italic leading-tight">
                            {cand.reason}
                          </p>
                        </div>
                      )
                    })}
                  </div>
                )}
              </div>

              {/* ─── LPM Qaror Xulosasi (Forwarding Decision Card) ─── */}
              <div
                className={cn(
                  'rounded-lg border p-3 flex flex-col gap-1.5 transition-all',
                  lpmResult.action === 'DROP'
                    ? 'border-red-500/40 bg-red-500/10 text-red-300'
                    : lpmResult.action === 'DIRECT'
                    ? 'border-blue-500/40 bg-blue-500/10 text-blue-200'
                    : 'border-emerald-500/40 bg-emerald-500/10 text-emerald-200'
                )}
              >
                <div className="flex items-center gap-2 font-bold text-xs">
                  {lpmResult.action === 'DROP' ? (
                    <AlertOctagon className="h-4 w-4 text-red-400" />
                  ) : lpmResult.action === 'DIRECT' ? (
                    <HomeIcon className="h-4 w-4 text-blue-400" />
                  ) : (
                    <CheckCircle2 className="h-4 w-4 text-emerald-400" />
                  )}
                  <span>{lpmResult.actionTitle}</span>
                </div>

                <div className="grid grid-cols-2 gap-2 text-[11px] font-mono bg-black/20 rounded p-2 mt-1">
                  <div>
                    <span className="text-muted-foreground block text-[10px]">Next-Hop:</span>
                    <span className="font-bold">{lpmResult.nextHop}</span>
                  </div>
                  <div>
                    <span className="text-muted-foreground block text-[10px]">Chiqish Interfeysi:</span>
                    <span className="font-bold">{lpmResult.outInterface}</span>
                  </div>
                </div>

                <p className="text-[11px] leading-relaxed opacity-90 mt-1 font-sans">
                  {lpmResult.actionDescription}
                </p>
              </div>
            </CardContent>
          </Card>
        </div>
      </div>
    </div>
  )
}

function HomeIcon(props: any) {
  return <Server {...props} />
}

// ──────────────── Suzuvchi Oyna sifatida ochish uchun Wrapper ────────────────
export function RoutingTableWindow({ win }: { win: Win }) {
  const devName = win.ref || 'r1'
  return (
    <WindowFrame
      win={win}
      icon={<Network className="h-5 w-5 text-emerald-400" />}
      title={`Routing Table & LPM — ${devName}`}
      sub="FIB va Longest Prefix Match Tahlili"
    >
      <RoutingTableExplorer deviceName={devName} win={win} />
    </WindowFrame>
  )
}
