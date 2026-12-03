/**
 * NetLab Subnet & VLSM Addressing Studio (IPAM) Helper
 * 
 * Provides client-side VLSM calculation, Cisco IOS CLI generation,
 * CSV export, and auto-detection of subnet requirements from canvas topology.
 */

import type { Project } from './types'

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

export interface SubnetRequirement {
  id: string
  name: string
  hosts: number
  device?: string
  interface?: string
  vlan?: number
  color?: string
  description?: string
}

export interface AllocatedSubnet {
  name: string
  requested_hosts: number
  allocated_size: number
  usable_hosts: number
  waste_hosts: number
  utilization_pct: number
  efficiency_pct: number
  cidr: string
  network_address: string
  prefix_len: number
  netmask: string
  wildcard: string
  broadcast_address: string
  first_usable: string
  last_usable: string
  usable_range: {
    first: string
    last: string
  }
  gateway: string
  device: string
  interface: string
  vlan?: number
  description: string
  color: string
}

export interface FreeBlock {
  cidr: string
  network_address: string
  prefix_len: number
  netmask: string
  size: number
}

export interface VlsmPlanResult {
  root_cidr: string
  root_network: string
  root_netmask: string
  root_prefix_len: number
  total_addresses: number
  allocated_addresses: number
  free_addresses: number
  overall_utilization_pct: number
  total_requested_hosts: number
  total_usable_hosts: number
  host_efficiency_pct: number
  subnets: AllocatedSubnet[]
  free_blocks: FreeBlock[]
}

export const SUBNET_PALETTE = [
  '#3b82f6', // blue
  '#10b981', // emerald
  '#8b5cf6', // purple
  '#f59e0b', // amber
  '#06b6d4', // cyan
  '#ec4899', // pink
  '#6366f1', // indigo
  '#14b8a6', // teal
  '#f97316', // orange
  '#84cc16', // lime
]

export function calculateHostBits(hosts: number): number {
  const req = Math.max(1, Math.floor(hosts))
  const neededTotal = req + 2
  let bits = 2
  while (1 << bits < neededTotal) {
    bits++
  }
  return bits
}

export function prefixToNetmask(prefixLen: number): string {
  const maskInt = prefixLen === 0 ? 0 : ((~0 << (32 - prefixLen)) >>> 0)
  return intToIp(maskInt)
}

export function prefixToWildcard(prefixLen: number): string {
  const maskInt = prefixLen === 0 ? 0 : ((~0 << (32 - prefixLen)) >>> 0)
  return intToIp((~maskInt) >>> 0)
}

export function calculateVlsmClient(rootCidr: string, requirements: SubnetRequirement[]): VlsmPlanResult {
  const parsed = parseCidr(rootCidr)
  const rootNetInt = parsed.netInt
  const rootPrefixLen = parsed.prefixLen
  const totalAddresses = 2 ** (32 - rootPrefixLen)
  const rootBroadcastInt = rootNetInt + totalAddresses - 1

  if (!requirements || requirements.length === 0) {
    return {
      root_cidr: `${parsed.netIp}/${rootPrefixLen}`,
      root_network: parsed.netIp,
      root_netmask: prefixToNetmask(rootPrefixLen),
      root_prefix_len: rootPrefixLen,
      total_addresses: totalAddresses,
      allocated_addresses: 0,
      free_addresses: totalAddresses,
      overall_utilization_pct: 0,
      total_requested_hosts: 0,
      total_usable_hosts: 0,
      host_efficiency_pct: 0,
      subnets: [],
      free_blocks: [{
        cidr: `${parsed.netIp}/${rootPrefixLen}`,
        network_address: parsed.netIp,
        prefix_len: rootPrefixLen,
        netmask: prefixToNetmask(rootPrefixLen),
        size: totalAddresses,
      }],
    }
  }

  // Talablarni nusxalab, hostlar soni bo'yicha kamayish tartibida saralaymiz
  const sorted = [...requirements]
    .map((r, i) => {
      const hosts = Math.max(1, Math.floor(r.hosts || 1))
      const hostBits = calculateHostBits(hosts)
      const blockSize = 1 << hostBits
      const prefixLen = 32 - hostBits
      return {
        ...r,
        hosts,
        hostBits,
        blockSize,
        prefixLen,
        origIdx: i,
        color: r.color || SUBNET_PALETTE[i % SUBNET_PALETTE.length],
      }
    })
    .sort((a, b) => b.hosts - a.hosts)

  let currentAddrInt = rootNetInt
  const allocations: AllocatedSubnet[] = []
  let totalAllocatedSize = 0
  let totalReqHosts = 0
  let totalUsableHosts = 0

  for (let i = 0; i < sorted.length; i++) {
    const item = sorted[i]
    const size = item.blockSize
    const prefix = item.prefixLen

    // Natural boundary alignment
    if (currentAddrInt % size !== 0) {
      currentAddrInt += size - (currentAddrInt % size)
    }

    const subEndInt = currentAddrInt + size - 1
    if (subEndInt > rootBroadcastInt) {
      throw new Error(
        `Root tarmoq "${rootCidr}" sig'imi yetarli emas! "${item.name}" (${item.hosts} host) uchun manzil yetmadi.`
      )
    }

    const netAddr = intToIp(currentAddrInt)
    const bcastAddr = intToIp(subEndInt)
    const netmask = prefixToNetmask(prefix)
    const wildcard = prefixToWildcard(prefix)
    const usableCount = size - 2
    const firstUsable = intToIp(currentAddrInt + 1)
    const lastUsable = intToIp(subEndInt - 1)
    const wasteHosts = usableCount - item.hosts
    const utilPct = usableCount > 0 ? Number(((item.hosts / usableCount) * 100).toFixed(2)) : 100
    const effPct = Number(((item.hosts / size) * 100).toFixed(2))

    allocations.push({
      name: item.name || `Subnet_${i + 1}`,
      requested_hosts: item.hosts,
      allocated_size: size,
      usable_hosts: usableCount,
      waste_hosts: wasteHosts,
      utilization_pct: utilPct,
      efficiency_pct: effPct,
      cidr: `${netAddr}/${prefix}`,
      network_address: netAddr,
      prefix_len: prefix,
      netmask,
      wildcard,
      broadcast_address: bcastAddr,
      first_usable: firstUsable,
      last_usable: lastUsable,
      usable_range: {
        first: firstUsable,
        last: lastUsable,
      },
      gateway: firstUsable,
      device: item.device || '',
      interface: item.interface || '',
      vlan: item.vlan,
      description: item.description || '',
      color: item.color,
    })

    currentAddrInt += size
    totalAllocatedSize += size
    totalReqHosts += item.hosts
    totalUsableHosts += usableCount
  }

  // Bo'sh CIDR bloklarni hisoblash
  const freeBlocks: FreeBlock[] = []
  let freeCursor = currentAddrInt
  while (freeCursor <= rootBroadcastInt) {
    const remaining = rootBroadcastInt - freeCursor + 1
    let maxBlockBits = 0
    while ((1 << (maxBlockBits + 1)) <= remaining && (freeCursor % (1 << (maxBlockBits + 1))) === 0) {
      maxBlockBits++
    }
    const blockSize = 1 << maxBlockBits
    const pfx = 32 - maxBlockBits
    freeBlocks.push({
      cidr: `${intToIp(freeCursor)}/${pfx}`,
      network_address: intToIp(freeCursor),
      prefix_len: pfx,
      netmask: prefixToNetmask(pfx),
      size: blockSize,
    })
    freeCursor += blockSize
  }

  const overallUtil = Number(((totalAllocatedSize / totalAddresses) * 100).toFixed(2))
  const hostEff = totalUsableHosts > 0 ? Number(((totalReqHosts / totalUsableHosts) * 100).toFixed(2)) : 0

  return {
    root_cidr: `${parsed.netIp}/${rootPrefixLen}`,
    root_network: parsed.netIp,
    root_netmask: prefixToNetmask(rootPrefixLen),
    root_prefix_len: rootPrefixLen,
    total_addresses: totalAddresses,
    allocated_addresses: totalAllocatedSize,
    free_addresses: totalAddresses - totalAllocatedSize,
    overall_utilization_pct: overallUtil,
    total_requested_hosts: totalReqHosts,
    total_usable_hosts: totalUsableHosts,
    host_efficiency_pct: hostEff,
    subnets: allocations,
    free_blocks: freeBlocks,
  }
}

export function generateCiscoConfig(subnets: AllocatedSubnet[]): string {
  const lines = [
    '!',
    '! =====================================================================',
    '! NetLab VLSM IPAM Studio: Cisco IOS Interface Configuration',
    '! Automated IP Plan Generation',
    '! =====================================================================',
    'configure terminal',
    '!',
  ]

  subnets.forEach((sub, idx) => {
    const rawIf = sub.interface || ''
    let ciscoIf = `GigabitEthernet0/${idx + 1}`
    if (rawIf.includes('eth')) {
      const port = rawIf.split('eth').pop() || `${idx + 1}`
      ciscoIf = `GigabitEthernet0/${port}`
    } else if (rawIf) {
      ciscoIf = rawIf
    }

    lines.push(`! --- Subnet: ${sub.name} [${sub.cidr}] (${sub.requested_hosts} hosts req, ${sub.usable_hosts} usable) ---`)
    if (sub.vlan) {
      const subIf = `${ciscoIf}.${sub.vlan}`
      lines.push(`interface ${subIf}`)
      lines.push(` encapsulation dot1Q ${sub.vlan}`)
      lines.push(` description [VLAN ${sub.vlan}] ${sub.name} Subnet`)
      lines.push(` ip address ${sub.gateway} ${sub.netmask}`)
      lines.push(' no shutdown')
    } else {
      lines.push(`interface ${ciscoIf}`)
      lines.push(` description LAN: ${sub.name} (${sub.requested_hosts} hosts)`)
      lines.push(` ip address ${sub.gateway} ${sub.netmask}`)
      lines.push(' no shutdown')
    }
    lines.push('!')
  })

  lines.push('end')
  lines.push('write memory')
  lines.push('')
  return lines.join('\n')
}

export function generateCsv(subnets: AllocatedSubnet[]): string {
  const headers = [
    'Subnet Name',
    'Requested Hosts',
    'Allocated Size',
    'Usable Hosts',
    'Prefix',
    'CIDR',
    'Network Address',
    'Subnet Mask',
    'Wildcard Mask',
    'First Usable IP',
    'Last Usable IP',
    'Broadcast Address',
    'Default Gateway',
    'Waste Hosts',
    'Utilization %',
    'Target Device',
    'Target Interface',
    'VLAN',
  ]

  const rows = [headers.join(',')]
  for (const s of subnets) {
    const escapeCsv = (str: any) => {
      const text = str === undefined || str === null ? '' : String(str)
      if (text.includes(',') || text.includes('"') || text.includes('\n')) {
        return `"${text.replace(/"/g, '""')}"`
      }
      return text
    }

    rows.push([
      escapeCsv(s.name),
      escapeCsv(s.requested_hosts),
      escapeCsv(s.allocated_size),
      escapeCsv(s.usable_hosts),
      escapeCsv(`/${s.prefix_len}`),
      escapeCsv(s.cidr),
      escapeCsv(s.network_address),
      escapeCsv(s.netmask),
      escapeCsv(s.wildcard),
      escapeCsv(s.first_usable),
      escapeCsv(s.last_usable),
      escapeCsv(s.broadcast_address),
      escapeCsv(s.gateway),
      escapeCsv(s.waste_hosts),
      escapeCsv(`${s.utilization_pct}%`),
      escapeCsv(s.device),
      escapeCsv(s.interface),
      escapeCsv(s.vlan !== undefined ? s.vlan : ''),
    ].join(','))
  }

  return rows.join('\n')
}

export function suggestSubnetsFromProject(project: Project): SubnetRequirement[] {
  const devs = project.devices || {}
  const links = project.links || {}
  const suggestions: SubnetRequirement[] = []
  const processed = new Set<string>()

  for (const [lid, link] of Object.entries(links)) {
    const da = link.a?.dev
    const pa = link.a?.port
    const db = link.b?.dev
    const pb = link.b?.port

    if (!da || !db || !devs[da] || !devs[db]) continue
    const ta = devs[da].type
    const tb = devs[db].type

    const isL2 = (t: string) => ['switch', 'p4switch', 'wifiap'].includes(t)
    const isHost = (t: string) => ['host', 'laptop', 'workstation', 'tablet', 'server', 'iot', 'ipphone', 'smartphone'].includes(t)

    // Router-to-Router -> WAN link
    if ((ta === 'router' || ta === 'sdnrouter') && (tb === 'router' || tb === 'sdnrouter')) {
      const key = [da, db].sort().join('-')
      if (!processed.has(key)) {
        processed.add(key)
        suggestions.push({
          id: `wan-${lid}`,
          name: `WAN_${da}_${db}`,
          hosts: 2,
          device: da,
          interface: `${da}-eth${pa}`,
          description: `P2P WAN Link (${da} <-> ${db})`,
          color: '#f59e0b',
        })
      }
    } else if ((ta === 'router' || ta === 'sdnrouter') && (isHost(tb) || isL2(tb))) {
      suggestions.push({
        id: `lan-${lid}`,
        name: `LAN_${da}_eth${pa}`,
        hosts: isL2(tb) ? 50 : 14,
        device: da,
        interface: `${da}-eth${pa}`,
        description: `LAN on ${da}-eth${pa} (${tb} ${db})`,
        color: '#3b82f6',
      })
    } else if ((tb === 'router' || tb === 'sdnrouter') && (isHost(ta) || isL2(ta))) {
      suggestions.push({
        id: `lan-${lid}`,
        name: `LAN_${db}_eth${pb}`,
        hosts: isL2(ta) ? 50 : 14,
        device: db,
        interface: `${db}-eth${pb}`,
        description: `LAN on ${db}-eth${pb} (${ta} ${da})`,
        color: '#10b981',
      })
    }
  }

  if (suggestions.length === 0) {
    return [
      { id: 'sub-1', name: 'IT_Department', hosts: 120, color: '#3b82f6' },
      { id: 'sub-2', name: 'HR_Staff', hosts: 50, color: '#10b981' },
      { id: 'sub-3', name: 'VoIP_Phones', hosts: 25, color: '#8b5cf6' },
      { id: 'sub-4', name: 'WAN_Primary', hosts: 2, color: '#f59e0b' },
    ]
  }

  return suggestions
}
