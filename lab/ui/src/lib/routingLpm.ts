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

export type RouteProtocol = 'C' | 'S' | 'O' | 'B' | 'I' | 'R' | 'K'

export interface RouteEntry {
  id: string
  prefix: string
  protocol: RouteProtocol
  protocolName: string
  ad: number
  metric: number
  nexthop: string
  iface: string
  active: boolean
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

  const matchedRoutes: RouteEntry[] = []
  for (const r of routes) {
    if (matchesSubnet(targetInt, r.netInt, r.maskInt)) {
      matchedRoutes.push(r)
    }
  }

  matchedRoutes.sort((a, b) => {
    if (b.prefixLen !== a.prefixLen) return b.prefixLen - a.prefixLen
    if (a.ad !== b.ad) return a.ad - b.ad
    return a.metric - b.metric
  })

  const winner = matchedRoutes.length > 0 ? matchedRoutes[0] : null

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
