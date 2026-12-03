export const clock = (ts?: number) => (ts ? new Date(ts * 1000) : new Date()).toTimeString().slice(0, 8)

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
    const orTokens = q.split(/\s+(?:or|\|\|)\s+/i)

    const orMatchers = orTokens.map((orClause) => {
      const andTokens = orClause.trim().split(/\s+(?:and|&&)\s+/i)

      const andMatchers = andTokens.map((clause) => {
        let trimmed = clause.trim()
        let negate = false
        if (trimmed.startsWith('!') || trimmed.toLowerCase().startsWith('not ')) {
          negate = true
          trimmed = trimmed.replace(/^(!|not\s+)/i, '').trim()
        }

        let matcher: (p: LivePacket) => boolean

        const protoShortcuts = ['tcp', 'udp', 'icmp', 'ospf', 'arp', 'bgp', 'dns', 'stp', 'lldp']
        if (protoShortcuts.includes(trimmed.toLowerCase())) {
          const target = trimmed.toUpperCase()
          matcher = (p) => p.proto === target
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

  if (!srcIp || !dstIp) {
    const ipPortMatch = summary.match(/(?:IP\s+)?(\d{1,3}(?:\.\d{1,3}){3})(?:\.(\d+))?\s*(?:>|->)\s*(\d{1,3}(?:\.\d{1,3}){3})(?:\.(\d+))?/i)
    if (ipPortMatch) {
      srcIp = ipPortMatch[1]
      if (ipPortMatch[2]) srcPort = parseInt(ipPortMatch[2], 10)
      dstIp = ipPortMatch[3]
      if (ipPortMatch[4]) dstPort = parseInt(ipPortMatch[4], 10)
    }
  }

  if (!srcIp && /who-has\s+(\S+)\s+tell\s+(\S+)/i.test(summary)) {
    const arpMatch = summary.match(/who-has\s+(\S+)\s+tell\s+(\S+)/i)
    if (arpMatch) {
      dstIp = arpMatch[1]
      srcIp = arpMatch[2]
    }
  }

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
