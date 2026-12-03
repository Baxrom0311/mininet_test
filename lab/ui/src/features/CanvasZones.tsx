/**
 * Canvas Subnet & VLAN Visual Boundaries (Zonalar).
 * Loyihadagi qurilmalarni Subnet (L3) va VLAN (L2) klasterlariga ajratib,
 * kanvasda chiroyli yarim shaffof rangli konturlar va interaktiv Zone Badge'lar chizadi.
 */
import { useMemo, useState } from 'react'
import { generateZonePath, getBounds, getCentroid, type BoundingBox, type Point } from '@/lib/convexHull'
import type { Project } from '@/lib/types'

export type ZoneMode = 'none' | 'subnet' | 'vlan' | 'all'

export interface ZoneColor {
  name: string
  fill: string
  stroke: string
  border: string
  bg: string
  text: string
  glow: string
}

export const ZONE_PALETTE: ZoneColor[] = [
  {
    name: 'Emerald',
    fill: 'rgba(16, 185, 129, 0.12)',
    stroke: 'rgba(16, 185, 129, 0.65)',
    border: 'rgba(16, 185, 129, 0.4)',
    bg: 'rgba(16, 185, 129, 0.15)',
    text: '#34d399',
    glow: 'rgba(16, 185, 129, 0.25)',
  },
  {
    name: 'Sky',
    fill: 'rgba(14, 165, 233, 0.12)',
    stroke: 'rgba(14, 165, 233, 0.65)',
    border: 'rgba(14, 165, 233, 0.4)',
    bg: 'rgba(14, 165, 233, 0.15)',
    text: '#38bdf8',
    glow: 'rgba(14, 165, 233, 0.25)',
  },
  {
    name: 'Indigo',
    fill: 'rgba(99, 102, 241, 0.12)',
    stroke: 'rgba(99, 102, 241, 0.65)',
    border: 'rgba(99, 102, 241, 0.4)',
    bg: 'rgba(99, 102, 241, 0.15)',
    text: '#818cf8',
    glow: 'rgba(99, 102, 241, 0.25)',
  },
  {
    name: 'Amber',
    fill: 'rgba(245, 158, 11, 0.12)',
    stroke: 'rgba(245, 158, 11, 0.65)',
    border: 'rgba(245, 158, 11, 0.4)',
    bg: 'rgba(245, 158, 11, 0.15)',
    text: '#fbbf24',
    glow: 'rgba(245, 158, 11, 0.25)',
  },
  {
    name: 'Rose',
    fill: 'rgba(244, 63, 94, 0.12)',
    stroke: 'rgba(244, 63, 94, 0.65)',
    border: 'rgba(244, 63, 94, 0.4)',
    bg: 'rgba(244, 63, 94, 0.15)',
    text: '#fb7185',
    glow: 'rgba(244, 63, 94, 0.25)',
  },
  {
    name: 'Violet',
    fill: 'rgba(139, 92, 246, 0.12)',
    stroke: 'rgba(139, 92, 246, 0.65)',
    border: 'rgba(139, 92, 246, 0.4)',
    bg: 'rgba(139, 92, 246, 0.15)',
    text: '#a78bfa',
    glow: 'rgba(139, 92, 246, 0.25)',
  },
  {
    name: 'Teal',
    fill: 'rgba(20, 184, 166, 0.12)',
    stroke: 'rgba(20, 184, 166, 0.65)',
    border: 'rgba(20, 184, 166, 0.4)',
    bg: 'rgba(20, 184, 166, 0.15)',
    text: '#2dd4bf',
    glow: 'rgba(20, 184, 166, 0.25)',
  },
  {
    name: 'Orange',
    fill: 'rgba(249, 115, 22, 0.12)',
    stroke: 'rgba(249, 115, 22, 0.65)',
    border: 'rgba(249, 115, 22, 0.4)',
    bg: 'rgba(249, 115, 22, 0.15)',
    text: '#fb923c',
    glow: 'rgba(249, 115, 22, 0.25)',
  },
  {
    name: 'Cyan',
    fill: 'rgba(6, 182, 212, 0.12)',
    stroke: 'rgba(6, 182, 212, 0.65)',
    border: 'rgba(6, 182, 212, 0.4)',
    bg: 'rgba(6, 182, 212, 0.15)',
    text: '#22d3ee',
    glow: 'rgba(6, 182, 212, 0.25)',
  },
]

export interface CanvasZone {
  id: string
  kind: 'subnet' | 'vlan'
  name: string
  label: string
  cidr?: string
  vlanId?: number
  deviceNames: string[]
  color: ZoneColor
  points: Point[]
  path: string
  bounds: BoundingBox
  centroid: Point
  badgePos: Point
}

/**
 * IP manzil va prefiksdan tarmoq CIDR'ini hisoblash (masalan, 192.168.1.45/24 -> 192.168.1.0/24).
 */
export function getIpv4Network(cidr: string): string | null {
  if (!cidr || typeof cidr !== 'string') return null
  const clean = cidr.trim()
  const slashIdx = clean.indexOf('/')
  const ipStr = slashIdx >= 0 ? clean.slice(0, slashIdx) : clean
  const prefix = slashIdx >= 0 ? parseInt(clean.slice(slashIdx + 1), 10) : 24

  if (isNaN(prefix) || prefix < 0 || prefix > 32) return null

  const parts = ipStr.split('.').map((p) => parseInt(p, 10))
  if (parts.length !== 4 || parts.some((p) => isNaN(p) || p < 0 || p > 255)) {
    return null
  }

  const ipInt = ((parts[0] << 24) | (parts[1] << 16) | (parts[2] << 8) | parts[3]) >>> 0
  const mask = prefix === 0 ? 0 : (~0 << (32 - prefix)) >>> 0
  const netInt = (ipInt & mask) >>> 0

  const netIp = [
    (netInt >>> 24) & 255,
    (netInt >>> 16) & 255,
    (netInt >>> 8) & 255,
    netInt & 255,
  ].join('.')

  return `${netIp}/${prefix}`
}

/**
 * Loyiha qurilmalaridan IP Subnet klasterlarini ajratib olish.
 */
export function extractSubnetZones(project: Project, padding = 42): CanvasZone[] {
  const subnetMap = new Map<string, Set<string>>()
  const devices = project.devices || {}

  // 1. Har bir qurilmaning interfeyslaridagi IP manzillarni tekshirish
  for (const [name, dev] of Object.entries(devices)) {
    const ifaces = (dev.config?.interfaces || {}) as Record<string, { ip?: string }>
    for (const ifcfg of Object.values(ifaces)) {
      if (!ifcfg?.ip) continue
      const net = getIpv4Network(ifcfg.ip)
      if (!net) continue
      // /32 loopback manzillarini yakka tarmoq sifatida ajratmaslik
      const prefix = parseInt(net.split('/')[1], 10)
      if (prefix === 32) continue

      if (!subnetMap.has(net)) subnetMap.set(net, new Set())
      subnetMap.get(net)!.add(name)
    }

    // Subinterfeyslarni ham tekshirish (masalan: r1-eth0.10)
    const subifaces = (dev.config?.subinterfaces || {}) as Record<string, { ip?: string }>
    for (const subcfg of Object.values(subifaces)) {
      if (!subcfg?.ip) continue
      const net = getIpv4Network(subcfg.ip)
      if (!net) continue
      if (!subnetMap.has(net)) subnetMap.set(net, new Set())
      subnetMap.get(net)!.add(name)
    }
  }

  // 2. Agar switch faqat bitta subnetdagi tugunlarga ulangan bo'lsa, uni ham kiritish
  for (const [name, dev] of Object.entries(devices)) {
    if (dev.type !== 'switch') continue
    const connectedNets = new Set<string>()
    for (const link of Object.values(project.links || {})) {
      let peer = ''
      if (link.a.dev === name) peer = link.b.dev
      else if (link.b.dev === name) peer = link.a.dev
      if (!peer) continue

      for (const [net, devSet] of subnetMap.entries()) {
        if (devSet.has(peer)) connectedNets.add(net)
      }
    }
    // Agar switch bitta aniq subnetga xizmat qilsa
    if (connectedNets.size === 1) {
      const singleNet = Array.from(connectedNets)[0]
      subnetMap.get(singleNet)?.add(name)
    }
  }

  // 3. Zonalarni CanvasZone tuzilmasiga o'girish
  const zones: CanvasZone[] = []
  let colorIdx = 0

  // Barqaror tartiblash
  const sortedNets = Array.from(subnetMap.keys()).sort()

  for (const net of sortedNets) {
    const devSet = subnetMap.get(net)!
    const devNames = Array.from(devSet).filter((n) => !!devices[n])
    if (devNames.length === 0) continue

    const points: Point[] = devNames.map((n) => ({ x: devices[n].x, y: devices[n].y }))
    const bounds = getBounds(points)
    const centroid = getCentroid(points)
    const color = ZONE_PALETTE[colorIdx % ZONE_PALETTE.length]
    colorIdx++

    const path = generateZonePath(points, padding)
    // Badge'ni zonaning eng yuqorisiga joylashtirish
    const badgePos: Point = {
      x: centroid.x,
      y: bounds.minY - padding - 10,
    }

    zones.push({
      id: `subnet-${net}`,
      kind: 'subnet',
      name: `Subnet ${net}`,
      label: `${net}`,
      cidr: net,
      deviceNames: devNames.sort(),
      color,
      points,
      path,
      bounds,
      centroid,
      badgePos,
    })
  }

  return zones
}

/**
 * Loyiha qurilmalaridan VLAN klasterlarini ajratib olish (L2 broadcast domenlari).
 */
export function extractVlanZones(project: Project, padding = 42): CanvasZone[] {
  const vlanMap = new Map<number, Set<string>>()
  const devices = project.devices || {}
  const links = project.links || {}

  // 1. Switch portlaridagi access va trunk VLAN konfiguratsiyasi
  for (const [name, dev] of Object.entries(devices)) {
    if (dev.type === 'switch') {
      const ports = (dev.config?.ports || {}) as Record<string, any>
      for (const [portNumStr, portCfg] of Object.entries(ports)) {
        const portNum = parseInt(portNumStr, 10)
        const mode = portCfg.mode || 'access'
        const vlan = parseInt(portCfg.vlan || '1', 10)

        if (mode === 'access' && vlan > 0) {
          if (!vlanMap.has(vlan)) vlanMap.set(vlan, new Set())
          vlanMap.get(vlan)!.add(name)

          // Ushbu portga ulangan qurilmani topish
          for (const link of Object.values(links)) {
            if (link.a.dev === name && link.a.port === portNum) {
              vlanMap.get(vlan)!.add(link.b.dev)
            } else if (link.b.dev === name && link.b.port === portNum) {
              vlanMap.get(vlan)!.add(link.a.dev)
            }
          }
        } else if (mode === 'trunk') {
          const allowed = (portCfg.allowed || []) as number[]
          for (const av of allowed) {
            const v = typeof av === 'number' ? av : parseInt(av, 10)
            if (v > 0) {
              if (!vlanMap.has(v)) vlanMap.set(v, new Set())
              vlanMap.get(v)!.add(name)
            }
          }
        }
      }
    }

    // Router / Host subinterfeyslari (masalan: r1-eth0.10 -> VLAN 10)
    const ifaces = (dev.config?.interfaces || {}) as Record<string, any>
    for (const [ifn, ifcfg] of Object.entries(ifaces)) {
      const match = ifn.match(/\.(\d+)$/)
      if (match) {
        const vlan = parseInt(match[1], 10)
        if (!vlanMap.has(vlan)) vlanMap.set(vlan, new Set())
        vlanMap.get(vlan)!.add(name)
      } else if (ifcfg.vlan) {
        const vlan = parseInt(ifcfg.vlan, 10)
        if (!vlanMap.has(vlan)) vlanMap.set(vlan, new Set())
        vlanMap.get(vlan)!.add(name)
      }
    }
  }

  // 2. Agar hech qanday maxsus VLAN topilmasa va faqat switch'lar bo'lsa, standart VLAN 1 klasteri
  if (vlanMap.size === 0) {
    const switchConnected = new Set<string>()
    for (const [name, dev] of Object.entries(devices)) {
      if (dev.type === 'switch') switchConnected.add(name)
    }
    if (switchConnected.size > 0) {
      for (const link of Object.values(links)) {
        if (switchConnected.has(link.a.dev)) switchConnected.add(link.b.dev)
        if (switchConnected.has(link.b.dev)) switchConnected.add(link.a.dev)
      }
      if (switchConnected.size >= 2) {
        vlanMap.set(1, switchConnected)
      }
    }
  }

  // 3. CanvasZone obyektlariga o'tkazish
  const zones: CanvasZone[] = []
  let colorIdx = 0
  const sortedVlans = Array.from(vlanMap.keys()).sort((a, b) => a - b)

  for (const vlan of sortedVlans) {
    const devSet = vlanMap.get(vlan)!
    const devNames = Array.from(devSet).filter((n) => !!devices[n])
    if (devNames.length === 0) continue

    const points: Point[] = devNames.map((n) => ({ x: devices[n].x, y: devices[n].y }))
    const bounds = getBounds(points)
    const centroid = getCentroid(points)
    const color = ZONE_PALETTE[(colorIdx + 2) % ZONE_PALETTE.length]
    colorIdx++

    const path = generateZonePath(points, padding)
    const badgePos: Point = {
      x: centroid.x,
      y: bounds.minY - padding - 10,
    }

    zones.push({
      id: `vlan-${vlan}`,
      kind: 'vlan',
      name: `VLAN ${vlan}`,
      label: `VLAN ${vlan}`,
      vlanId: vlan,
      deviceNames: devNames.sort(),
      color,
      points,
      path,
      bounds,
      centroid,
      badgePos,
    })
  }

  return zones
}

export interface CanvasZonesProps {
  project: Project
  mode: ZoneMode
  padding?: number
  selectedDeviceIds?: string[]
  onSelectZone?: (deviceNames: string[]) => void
}

/**
 * Kanvasda Subnet va VLAN zonalari qatlamini (SVG overlay) chizuvchi asosiy komponent.
 */
export function CanvasZones({
  project,
  mode,
  padding = 40,
  selectedDeviceIds = [],
  onSelectZone,
}: CanvasZonesProps) {
  const [hoveredZoneId, setHoveredZoneId] = useState<string | null>(null)

  const subnetZones = useMemo(() => {
    if (mode !== 'subnet' && mode !== 'all') return []
    return extractSubnetZones(project, padding)
  }, [project, mode, padding])

  const vlanZones = useMemo(() => {
    if (mode !== 'vlan' && mode !== 'all') return []
    return extractVlanZones(project, padding)
  }, [project, mode, padding])

  const allZones = useMemo(() => [...subnetZones, ...vlanZones], [subnetZones, vlanZones])

  if (mode === 'none' || allZones.length === 0) {
    return null
  }

  return (
    <g className="canvas-zones-layer pointer-events-auto select-none">
      <defs>
        {allZones.map((zone) => (
          <filter key={`glow-${zone.id}`} id={`glow-${zone.id}`} x="-20%" y="-20%" width="140%" height="140%">
            <feDropShadow dx="0" dy="0" stdDeviation="6" floodColor={zone.color.stroke} floodOpacity="0.4" />
          </filter>
        ))}
      </defs>

      {/* Zonalar fon qatlami (SVG Path konturi) */}
      {allZones.map((zone) => {
        const isHovered = hoveredZoneId === zone.id
        const isFullySelected =
          zone.deviceNames.length > 0 &&
          zone.deviceNames.every((name) => selectedDeviceIds.includes(name))

        const strokeWidth = isHovered || isFullySelected ? 2.5 : 1.6
        const strokeDasharray = isFullySelected ? undefined : '6 4'

        return (
          <g
            key={`zone-poly-${zone.id}`}
            className="transition-all duration-200 cursor-pointer"
            onMouseEnter={() => setHoveredZoneId(zone.id)}
            onMouseLeave={() => setHoveredZoneId(null)}
            onClick={(e) => {
              e.stopPropagation()
              onSelectZone?.(zone.deviceNames)
            }}
          >
            <path
              d={zone.path}
              fill={isHovered ? zone.color.bg : zone.color.fill}
              stroke={zone.color.stroke}
              strokeWidth={strokeWidth}
              strokeDasharray={strokeDasharray}
              filter={isHovered ? `url(#glow-${zone.id})` : undefined}
              className="transition-[fill,stroke-width] duration-150"
            />
          </g>
        )
      })}

      {/* Har bir zona tepasidagi Interaktiv Zone Badge */}
      {allZones.map((zone) => {
        const isHovered = hoveredZoneId === zone.id
        const count = zone.deviceNames.length
        const badgeTitle = `${zone.label} · ${count} ta qurilma`
        const textWidth = Math.max(110, badgeTitle.length * 6.5 + 28)
        const badgeHeight = 22
        const bx = zone.badgePos.x - textWidth / 2
        const by = zone.badgePos.y

        return (
          <g
            key={`zone-badge-${zone.id}`}
            transform={`translate(${bx}, ${by})`}
            className="cursor-pointer group"
            onMouseEnter={() => setHoveredZoneId(zone.id)}
            onMouseLeave={() => setHoveredZoneId(null)}
            onClick={(e) => {
              e.stopPropagation()
              onSelectZone?.(zone.deviceNames)
            }}
          >
            {/* Badge orqa foni */}
            <rect
              x={0}
              y={0}
              width={textWidth}
              height={badgeHeight}
              rx={11}
              fill="hsl(var(--card))"
              stroke={zone.color.stroke}
              strokeWidth={isHovered ? 2 : 1.2}
              style={{
                filter: isHovered
                  ? `drop-shadow(0 2px 8px ${zone.color.glow})`
                  : 'drop-shadow(0 2px 4px rgba(0,0,0,0.25))',
              }}
              className="transition-all duration-150"
            />

            {/* Rangli nishon indikatori (dot) */}
            <circle
              cx={12}
              cy={badgeHeight / 2}
              r={4}
              fill={zone.color.text}
              stroke="hsl(var(--background))"
              strokeWidth={1}
            />

            {/* Matn */}
            <text
              x={22}
              y={badgeHeight / 2 + 3.5}
              fill={zone.color.text}
              fontSize={10}
              fontWeight="600"
              fontFamily="monospace"
              className="select-none pointer-events-none"
            >
              {zone.label}
              <tspan fill="hsl(var(--muted-foreground))" fontWeight="normal" dx={6}>
                ({count})
              </tspan>
            </text>

            <title>{`Zonani tanlash uchun bosing: ${zone.name} (${zone.deviceNames.join(', ')})`}</title>
          </g>
        )
      })}
    </g>
  )
}
