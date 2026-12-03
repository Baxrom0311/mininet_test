/** Multi-Device Cluster CLI va Broadcast Terminal yordamchi funksiyalari. */

export interface ClusterDeviceResult {
  output: string
  error: string
  returncode: number
  elapsed_ms: number
  ok: boolean
}

export type TargetGroupKey = 'all' | 'routers' | 'switches' | 'hosts' | 'l3' | 'l2'

export interface ParsedPingStats {
  transmitted: number
  received: number
  lossPct: number
  rttAvgMs: number | null
  ok: boolean
}

/** Ping chiqishidan statistikalarni chiqarib oladi */
export function parsePingOutput(raw: string): ParsedPingStats {
  let transmitted = 0
  let received = 0
  let lossPct = 100
  let rttAvgMs: number | null = null

  // 3 packets transmitted, 3 received, 0% packet loss
  const statMatch = raw.match(/(\d+)\s+packets transmitted,\s+(\d+)\s+(?:packets\s+)?received,\s+([\d\.]+)%\s+packet loss/i)
  if (statMatch) {
    transmitted = parseInt(statMatch[1], 10)
    received = parseInt(statMatch[2], 10)
    lossPct = parseFloat(statMatch[3])
  }

  // rtt min/avg/max/mdev = 0.35/0.45/0.55/0.05 ms yoki rtt avg 8.35 ms
  const rttMatch = raw.match(/rtt\s+(?:min\/avg\/max(?:\/mdev)?\s*=\s*[\d\.]+\/([\d\.]+)|avg\s+([\d\.]+))/i)
  if (rttMatch) {
    const val = rttMatch[1] || rttMatch[2]
    if (val) rttAvgMs = parseFloat(val)
  }

  return {
    transmitted,
    received,
    lossPct,
    rttAvgMs,
    ok: received > 0 && lossPct < 100,
  }
}

/** Qurilmalarni turlari bo'yicha guruhlaydi */
export function groupDevicesByType(devices: Record<string, { type: string }>): Record<TargetGroupKey, string[]> {
  const all = Object.keys(devices)
  const routers = all.filter((d) => ['router', 'sdnrouter'].includes(devices[d]?.type))
  const switches = all.filter((d) => ['switch', 'p4switch', 'wifiap'].includes(devices[d]?.type))
  const hosts = all.filter((d) => ['host', 'laptop', 'workstation', 'tablet', 'server', 'iot', 'ipphone', 'smartphone'].includes(devices[d]?.type))
  const l3 = all.filter((d) => ['router', 'sdnrouter', 'host', 'laptop', 'workstation', 'tablet', 'server', 'iot', 'ipphone', 'smartphone'].includes(devices[d]?.type))
  const l2 = all.filter((d) => ['switch', 'p4switch', 'wifiap'].includes(devices[d]?.type))

  return {
    all,
    routers,
    switches,
    hosts,
    l3,
    l2,
  }
}

/** Natijalarni qidiruv so'rovi bo'yicha saralaydi */
export function filterDeviceResults(
  devices: string[],
  results: Record<string, ClusterDeviceResult>,
  devicesMeta: Record<string, { type: string }>,
  query: string
): string[] {
  const q = query.trim().toLowerCase()
  if (!q) return devices

  return devices.filter((dev) => {
    const dType = (devicesMeta[dev]?.type || '').toLowerCase()
    const out = (results[dev]?.output || '').toLowerCase()
    const err = (results[dev]?.error || '').toLowerCase()
    return dev.toLowerCase().includes(q) || dType.includes(q) || out.includes(q) || err.includes(q)
  })
}

/** Klaster bajarilishini Markdown hisobotiga aylantiradi */
export function formatClusterReport(
  command: string,
  devices: string[],
  results: Record<string, ClusterDeviceResult>,
  devicesMeta?: Record<string, { type: string }>
): string {
  const lines: string[] = [
    `# NetLab Cluster CLI Natijalari`,
    `Buyruq: \`${command}\``,
    `Qurilmalar soni: ${devices.length}`,
    '',
  ]

  for (const dev of devices) {
    const res = results[dev]
    const devType = devicesMeta?.[dev]?.type || 'unknown'
    lines.push(`## [${dev}] (${devType})`)
    if (res) {
      lines.push(`Holat: ${res.ok ? 'Muvaffaqiyatli (OK)' : 'Xatolik'} | Vaqt: ${res.elapsed_ms} ms`)
      lines.push('```')
      lines.push(res.output || res.error || '(bo\'sh chiqish)')
      lines.push('```')
    } else {
      lines.push('*(Buyruq bajarilmagan)*')
    }
    lines.push('')
  }

  return lines.join('\n')
}
