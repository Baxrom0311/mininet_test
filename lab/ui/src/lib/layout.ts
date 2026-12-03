/**
 * Network Topology Auto-Layout & Force-Directed Physics Engine
 *
 * Algoritmlar:
 * 1. hierarchicalLayout (Spine/Core -> Leaf/Distribution -> Host/Access)
 * 2. forceDirectedLayout (Fruchterman-Reingold physics simulation)
 * 3. circularLayout (Ring/Cycle topologiyalar uchun doiraviy tartiblash)
 * 4. animateLayoutTransition (Koordinatalar o'zgarganda 60fps silliq o'tish animatsiyasi)
 */

import type { Project } from './types'

export type LayoutType = 'hierarchical' | 'force' | 'circular'
export type LayoutDirection = 'TB' | 'BT' | 'LR' | 'RL'

export interface AutoLayoutOptions {
  direction?: LayoutDirection
  iterations?: number
  width?: number
  height?: number
  radius?: number
  durationMs?: number
}

// Global faol animatsiyani bekor qilish ko'rsatkichi
let activeAnimationCancel: (() => void) | null = null

/**
 * Easing funksiyasi: silliq tezlashish va sekinlashish (easeInOutCubic)
 */
export function easeInOutCubic(t: number): number {
  return t < 0.5 ? 4 * t * t * t : 1 - Math.pow(-2 * t + 2, 3) / 2
}

/**
 * Topologiyadagi qo'shnilik ro'yxatini (adj) shakllantirish
 */
function buildGraph(project: Project) {
  const devices = project.devices || {}
  const names = Object.keys(devices)
  const adj: Record<string, string[]> = {}
  for (const n of names) adj[n] = []

  for (const link of Object.values(project.links || {}) as any[]) {
    const a = link.a?.dev
    const b = link.b?.dev
    if (a && b && a !== b && adj[a] && adj[b]) {
      if (!adj[a].includes(b)) adj[a].push(b)
      if (!adj[b].includes(a)) adj[b].push(a)
    }
  }

  return { devices, names, adj }
}

/**
 * Qurilmaning tarmoqdagi o'rnini (tier) aniqlash
 */
function classifyTier(name: string, dev: any, adj: Record<string, string[]>, devices: Record<string, any>): number {
  const dtype = (dev.type || '').toLowerCase()
  const nameL = name.toLowerCase()

  // 1. Host, laptop, workstation, tablet, iot, ipphone, smartphone va serverlar har doim pastki qatlam (Tier 3)
  if (
    ['host', 'laptop', 'workstation', 'tablet', 'server', 'iot', 'ipphone', 'smartphone'].includes(dtype) ||
    ['pc', 'lap', 'ws', 'tab', 'tablet', 'iot', 'sensor', 'phone', 'sp', 'srv', 'server', 'host', 'client', 'laptop', 'workstation', 'ipphone', 'smartphone'].some((k) => nameL.includes(k))
  ) {
    return 3
  }

  // 2. Nomiga ko'ra
  if (['spine', 'core', 'border', 'wan', 'bb', 'backbone', 'gw'].some((k) => nameL.includes(k))) {
    return 0
  }
  if (['dist', 'distribution', 'agg', 'leaf', 'tor'].some((k) => nameL.includes(k))) {
    return 1
  }
  if (['access', 'acc', 'edge'].some((k) => nameL.includes(k))) {
    return 2
  }

  // 3. Routerlar -> Core (Tier 0)
  if (['router', 'sdnrouter'].includes(dtype)) {
    return 0
  }

  // 4. Wi-Fi AP -> Access (Tier 2)
  if (dtype === 'wifiap') {
    return 2
  }

  // 5. Kalitlar (Switch / P4Switch)
  if (['switch', 'p4switch'].includes(dtype)) {
    const neighbors = adj[name] || []
    const hasHost = neighbors.some((nbr) => ['host', 'laptop', 'workstation', 'tablet', 'server', 'iot', 'ipphone', 'smartphone'].includes(devices[nbr]?.type))
    const hasRouter = neighbors.some((nbr) => ['router', 'sdnrouter'].includes(devices[nbr]?.type))

    if (hasRouter && !hasHost) return 0 // Spine switch
    if (hasHost && !hasRouter) return 2 // Access switch
    return 1 // Distribution / Leaf switch
  }

  return 1
}

/**
 * 1. Qatlamli Ierarxik Tekislash (Hierarchical Layout)
 */
export function hierarchicalLayout(
  project: Project,
  direction: LayoutDirection = 'TB'
): Record<string, { x: number; y: number }> {
  const { devices, names, adj } = buildGraph(project)
  if (!names.length) return {}

  const tierAssignment: Record<string, number> = {}
  for (const n of names) {
    tierAssignment[n] = classifyTier(n, devices[n], adj, devices)
  }

  const usedTiers = Array.from(new Set(Object.values(tierAssignment))).sort((a, b) => a - b)
  const tierRemap: Record<number, number> = {}
  usedTiers.forEach((t, i) => { tierRemap[t] = i })

  const layers: Record<number, string[]> = {}
  for (let i = 0; i < usedTiers.length; i++) layers[i] = []
  for (const [n, t] of Object.entries(tierAssignment)) {
    layers[tierRemap[t]].push(n)
  }

  // Sugiyama Barycenter Heuristic (kesishuvlarni minimallashtirish)
  if (layers[0]) {
    layers[0].sort((a, b) => (adj[b]?.length || 0) - (adj[a]?.length || 0) || a.localeCompare(b))
  }

  for (let lIdx = 1; lIdx < usedTiers.length; lIdx++) {
    const prevLayer = layers[lIdx - 1]
    const prevPos: Record<string, number> = {}
    prevLayer.forEach((n, idx) => { prevPos[n] = idx })

    const barycenter = (node: string) => {
      const nbrs = (adj[node] || []).filter((nbr) => nbr in prevPos).map((nbr) => prevPos[nbr])
      return nbrs.length ? nbrs.reduce((a, b) => a + b, 0) / nbrs.length : 999
    }

    layers[lIdx].sort((a, b) => barycenter(a) - barycenter(b) || (adj[b]?.length || 0) - (adj[a]?.length || 0) || a.localeCompare(b))
  }

  const maxNodesInLayer = Math.max(...Object.values(layers).map((l) => l.length))
  const layerCount = usedTiers.length
  const coords: Record<string, { x: number; y: number }> = {}

  if (direction === 'TB' || direction === 'BT') {
    const xSpacing = Math.max(140, Math.min(240, Math.floor(1000 / Math.max(maxNodesInLayer, 1))))
    const yGap = 180
    const centerX = 600

    for (let lIdx = 0; lIdx < layerCount; lIdx++) {
      const nodes = layers[lIdx]
      const effLayer = direction === 'TB' ? lIdx : (layerCount - 1 - lIdx)
      const y = 120 + effLayer * yGap
      const layerW = (nodes.length - 1) * xSpacing
      const startX = centerX - layerW / 2

      nodes.forEach((n, idx) => {
        coords[n] = { x: Math.round(startX + idx * xSpacing), y: Math.round(y) }
      })
    }
  } else {
    // LR yoki RL
    const xGap = 220
    const ySpacing = Math.max(120, Math.min(200, Math.floor(800 / Math.max(maxNodesInLayer, 1))))
    const centerY = 400

    for (let lIdx = 0; lIdx < layerCount; lIdx++) {
      const nodes = layers[lIdx]
      const effLayer = direction === 'LR' ? lIdx : (layerCount - 1 - lIdx)
      const x = 140 + effLayer * xGap
      const layerH = (nodes.length - 1) * ySpacing
      const startY = centerY - layerH / 2

      nodes.forEach((n, idx) => {
        coords[n] = { x: Math.round(x), y: Math.round(startY + idx * ySpacing) }
      })
    }
  }

  // Xavfsiz chegaraga surish
  const allX = Object.values(coords).map((c) => c.x)
  const allY = Object.values(coords).map((c) => c.y)
  const minX = Math.min(...allX)
  const minY = Math.min(...allY)
  const shiftX = Math.max(0, 100 - minX)
  const shiftY = Math.max(0, 100 - minY)

  if (shiftX > 0 || shiftY > 0) {
    for (const n of Object.keys(coords)) {
      coords[n] = { x: coords[n].x + shiftX, y: coords[n].y + shiftY }
    }
  }

  return coords
}

/**
 * 2. Force-Directed Layout (Fruchterman-Reingold Fizika Simulyatsiyasi)
 */
export function forceDirectedLayout(
  project: Project,
  iterations = 120,
  width = 1200,
  height = 800
): Record<string, { x: number; y: number }> {
  const { devices, names, adj } = buildGraph(project)
  const n = names.length
  if (!n) return {}
  if (n === 1) return { [names[0]]: { x: Math.round(width / 2), y: Math.round(height / 2) } }

  const pad = 90
  const simW = Math.max(400, width - 2 * pad)
  const simH = Math.max(300, height - 2 * pad)
  const area = simW * simH

  let k = 0.85 * Math.sqrt(area / n)
  k = Math.max(80, Math.min(320, k))
  const k2 = k * k

  const centerCx = width / 2
  const centerCy = height / 2

  const pos: Record<string, { x: number; y: number }> = {}
  const allHaveCoords = names.every(
    (name) => typeof devices[name]?.x === 'number' && typeof devices[name]?.y === 'number'
  )

  if (allHaveCoords) {
    for (const name of names) {
      pos[name] = { x: devices[name].x, y: devices[name].y }
    }
  } else {
    const rInit = Math.min(simW, simH) * 0.35
    names.forEach((name, i) => {
      const angle = (2 * Math.PI * i) / n
      pos[name] = {
        x: centerCx + rInit * Math.cos(angle) + (i % 3 - 1) * 5,
        y: centerCy + rInit * Math.sin(angle) + (((i * 2) % 3) - 1) * 5,
      }
    })
  }

  // To'qnashgan nuqtalarga ozgina jitter
  for (let i = 0; i < n; i++) {
    for (let j = i + 1; j < n; j++) {
      const u = names[i]
      const v = names[j]
      const dx = pos[u].x - pos[v].x
      const dy = pos[u].y - pos[v].y
      if (Math.abs(dx) < 1e-3 && Math.abs(dy) < 1e-3) {
        pos[u].x += (i + 1) * 4
        pos[u].y += (i + 1) * 4
      }
    }
  }

  // Links juftliklari
  const edgePairs: [string, string][] = []
  const seenEdges = new Set<string>()
  for (const u of names) {
    for (const v of adj[u] || []) {
      const key = u < v ? `${u}:${v}` : `${v}:${u}`
      if (!seenEdges.has(key)) {
        seenEdges.add(key)
        edgePairs.push([u, v])
      }
    }
  }

  const initTemp = Math.min(simW, simH) / 6
  const numSteps = Math.max(20, Math.min(400, iterations))

  for (let step = 0; step < numSteps; step++) {
    const temp = Math.max(1, initTemp * (1 - step / numSteps))
    const disp: Record<string, { x: number; y: number }> = {}
    for (const u of names) disp[u] = { x: 0, y: 0 }

    // 1. Repulsion (Itarishish)
    for (let i = 0; i < n; i++) {
      const u = names[i]
      const pu = pos[u]
      for (let j = i + 1; j < n; j++) {
        const v = names[j]
        const pv = pos[v]
        let dx = pu.x - pv.x
        let dy = pu.y - pv.y
        let dist = Math.sqrt(dx * dx + dy * dy)
        if (dist < 0.01) {
          dist = 0.01
          dx = 0.01
          dy = 0.01
        }
        const rep = k2 / dist
        const fx = (dx / dist) * rep
        const fy = (dy / dist) * rep

        disp[u].x += fx
        disp[u].y += fy
        disp[v].x -= fx
        disp[v].y -= fy
      }
    }

    // 2. Attraction (Kabellar bo'ylab tortilish)
    for (const [u, v] of edgePairs) {
      const pu = pos[u]
      const pv = pos[v]
      let dx = pu.x - pv.x
      let dy = pu.y - pv.y
      let dist = Math.sqrt(dx * dx + dy * dy)
      if (dist < 0.01) dist = 0.01
      const att = (dist * dist) / k
      const fx = (dx / dist) * att
      const fy = (dy / dist) * att

      disp[u].x -= fx
      disp[u].y -= fy
      disp[v].x += fx
      disp[v].y += fy
    }

    // 3. Markaziy gravitatsiya
    for (const u of names) {
      const dx = pos[u].x - centerCx
      const dy = pos[u].y - centerCy
      const distC = Math.sqrt(dx * dx + dy * dy)
      const grav = 0.03 * distC
      disp[u].x -= (dx / Math.max(distC, 1)) * grav
      disp[u].y -= (dy / Math.max(distC, 1)) * grav
    }

    // 4. Harakatlantirish va chegaralash
    for (const u of names) {
      const dx = disp[u].x
      const dy = disp[u].y
      const dLen = Math.sqrt(dx * dx + dy * dy)
      if (dLen > 0) {
        const stepSize = Math.min(dLen, temp)
        pos[u].x += (dx / dLen) * stepSize
        pos[u].y += (dy / dLen) * stepSize
      }
      pos[u].x = Math.max(pad, Math.min(width - pad, pos[u].x))
      pos[u].y = Math.max(pad, Math.min(height - pad, pos[u].y))
    }
  }

  // Markazlashtirish
  const allX = names.map((u) => pos[u].x)
  const allY = names.map((u) => pos[u].y)
  const minX = Math.min(...allX)
  const maxX = Math.max(...allX)
  const minY = Math.min(...allY)
  const maxY = Math.max(...allY)

  const wBox = maxX - minX
  const hBox = maxY - minY
  const currCx = minX + wBox / 2
  const currCy = minY + hBox / 2
  const shiftX = centerCx - currCx
  const shiftY = centerCy - currCy

  const coords: Record<string, { x: number; y: number }> = {}
  for (const u of names) {
    coords[u] = {
      x: Math.round(pos[u].x + shiftX),
      y: Math.round(pos[u].y + shiftY),
    }
  }

  return coords
}

/**
 * 3. Halqa / Doiraviy Tekislash (Circular Layout)
 */
export function circularLayout(project: Project, radius = 320): Record<string, { x: number; y: number }> {
  const { names, adj } = buildGraph(project)
  const n = names.length
  if (!n) return {}

  radius = Math.max(80, radius)
  const cx = Math.max(radius + 120, 600)
  const cy = Math.max(radius + 100, 420)

  if (n === 1) return { [names[0]]: { x: cx, y: cy } }

  // Siklik ketma-ketlikni topish
  const visited = new Set<string>()
  const ordered: string[] = []

  const unvisited = [...names].sort((a, b) => {
    const degA = adj[a]?.length || 0
    const degB = adj[b]?.length || 0
    return (degA !== 2 ? 1 : 0) - (degB !== 2 ? 1 : 0) || degB - degA || a.localeCompare(b)
  })

  for (const start of unvisited) {
    if (visited.has(start)) continue
    let curr: string | null = start
    while (curr && !visited.has(curr)) {
      visited.add(curr)
      ordered.push(curr)
      const nextCandidates: string[] = (adj[curr] || []).filter((nbr: string) => !visited.has(nbr))
      if (nextCandidates.length) {
        nextCandidates.sort((a: string, b: string) => (adj[b]?.length || 0) - (adj[a]?.length || 0) || a.localeCompare(b))
        curr = nextCandidates[0]
      } else {
        curr = null
      }
    }
  }

  for (const name of names) {
    if (!visited.has(name)) ordered.push(name)
  }

  const coords: Record<string, { x: number; y: number }> = {}
  const angleStep = (2 * Math.PI) / n

  ordered.forEach((name, i) => {
    const angle = -Math.PI / 2 + i * angleStep
    coords[name] = {
      x: Math.round(cx + radius * Math.cos(angle)),
      y: Math.round(cy + radius * Math.sin(angle)),
    }
  })

  return coords
}

/**
 * Berilgan tur bo'yicha koordinatalarni hisoblab beradi
 */
export function computeLayout(
  type: LayoutType,
  project: Project,
  options: AutoLayoutOptions = {}
): Record<string, { x: number; y: number }> {
  if (type === 'hierarchical') {
    return hierarchicalLayout(project, options.direction || 'TB')
  }
  if (type === 'force') {
    return forceDirectedLayout(
      project,
      options.iterations || 120,
      options.width || 1200,
      options.height || 800
    )
  }
  if (type === 'circular') {
    return circularLayout(project, options.radius || 320)
  }
  return {}
}

/**
 * 4. Silliq O'tish Animatsiyasi (60fps Smooth Animation Transition)
 */
export function animateLayoutTransition(
  startPositions: Record<string, { x: number; y: number }>,
  targetPositions: Record<string, { x: number; y: number }>,
  onUpdate: (deltas: Record<string, { x: number; y: number }>) => void,
  onComplete: () => void,
  durationMs = 450
): () => void {
  // Oldingi faol animatsiyani to'xtatish
  if (activeAnimationCancel) {
    activeAnimationCancel()
    activeAnimationCancel = null
  }

  let startTime: number | null = null
  let frameId: number | null = null
  let cancelled = false

  const cancel = () => {
    cancelled = true
    if (frameId !== null && typeof cancelAnimationFrame !== 'undefined') {
      cancelAnimationFrame(frameId)
    }
  }
  activeAnimationCancel = cancel

  const step = (now: number) => {
    if (cancelled) return
    if (startTime === null) startTime = now
    const elapsed = now - startTime
    const progress = Math.min(1, elapsed / durationMs)
    const eased = easeInOutCubic(progress)

    const frameDeltas: Record<string, { x: number; y: number }> = {}
    for (const [name, target] of Object.entries(targetPositions)) {
      const start = startPositions[name] || target
      frameDeltas[name] = {
        x: Math.round(start.x + (target.x - start.x) * eased),
        y: Math.round(start.y + (target.y - start.y) * eased),
      }
    }

    if (progress < 1) {
      onUpdate(frameDeltas)
      if (typeof requestAnimationFrame !== 'undefined') {
        frameId = requestAnimationFrame(step)
      }
    } else {
      activeAnimationCancel = null
      onComplete()
    }
  }

  if (typeof requestAnimationFrame !== 'undefined') {
    frameId = requestAnimationFrame(step)
  } else {
    onComplete()
  }

  return cancel
}
