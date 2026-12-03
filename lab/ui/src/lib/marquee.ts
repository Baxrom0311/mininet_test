/**
 * Marquee Box (To'rtburchak ramka orqali tanlash) va hit-testing algoritmi.
 * Kanvasdagi tugunlar bilan kesishuv, ichiga olish va ko'p tugunli tekislash (alignment) amallari.
 */

export interface MarqueePoint {
  x: number
  y: number
}

export interface MarqueeRect {
  x: number
  y: number
  width: number
  height: number
}

export interface MarqueeOptions {
  /**
   * Tanlash rejimi:
   * - 'intersects': Ramka tugun chegarasiga (radius) tegishi kifoya (sukut bo'yicha)
   * - 'contains': Tugun to'liq ramka ichida bo'lishi kerak
   * - 'center': Tugun markazi ramka ichida bo'lishi kerak
   */
  mode?: 'intersects' | 'contains' | 'center'
  /**
   * Tugun aylanasi radiusi (sukut bo'yicha 26px)
   */
  deviceRadius?: number
}

export interface SelectionBounds {
  minX: number
  minY: number
  maxX: number
  maxY: number
  width: number
  height: number
  centerX: number
  centerY: number
}

/**
 * Boshlang'ich va joriy sichqoncha nuqtalaridan to'g'rilangan to'rtburchak hosil qilish.
 */
export function computeMarqueeRect(start: MarqueePoint, current: MarqueePoint): MarqueeRect {
  return {
    x: Math.min(start.x, current.x),
    y: Math.min(start.y, current.y),
    width: Math.abs(current.x - start.x),
    height: Math.abs(current.y - start.y),
  }
}

/**
 * Nuqta to'rtburchak ramka ichidaligini tekshirish.
 */
export function isPointInMarquee(point: MarqueePoint, rect: MarqueeRect): boolean {
  return (
    point.x >= rect.x &&
    point.x <= rect.x + rect.width &&
    point.y >= rect.y &&
    point.y <= rect.y + rect.height
  )
}

/**
 * Berilgan qurilma (markazi x, y) Marquee ramkasi bilan to'qnashishini tekshirish.
 */
export function isDeviceInMarquee(
  device: { x: number; y: number },
  rect: MarqueeRect,
  options?: MarqueeOptions
): boolean {
  const mode = options?.mode ?? 'intersects'
  const r = options?.deviceRadius ?? 26

  if (mode === 'center') {
    return isPointInMarquee({ x: device.x, y: device.y }, rect)
  }

  if (mode === 'contains') {
    return (
      device.x - r >= rect.x &&
      device.x + r <= rect.x + rect.width &&
      device.y - r >= rect.y &&
      device.y + r <= rect.y + rect.height
    )
  }

  // mode === 'intersects': Aylananing to'rtburchak bilan eng yaqin nuqtasi masofasi
  const closestX = Math.max(rect.x, Math.min(device.x, rect.x + rect.width))
  const closestY = Math.max(rect.y, Math.min(device.y, rect.y + rect.height))
  const distSq = (device.x - closestX) ** 2 + (device.y - closestY) ** 2

  return distSq <= r * r
}

/**
 * Loyihadagi barcha qurilmalar orasidan Marquee ramkasi ichiga tushganlarini topish.
 */
export function findDevicesInMarquee(
  devices: Record<string, { x: number; y: number }>,
  rect: MarqueeRect,
  options?: MarqueeOptions
): string[] {
  // 3px dan kichik ramkalarni tasodifiy bosish deb hisoblaymiz
  if (rect.width < 3 && rect.height < 3) return []

  const matched: string[] = []
  for (const [name, d] of Object.entries(devices)) {
    if (isDeviceInMarquee(d, rect, options)) {
      matched.push(name)
    }
  }
  return matched
}

/**
 * Tanlangan qurilmalar guruhining tashqi chegaralarini hisoblash.
 */
export function getSelectionBounds(
  devices: Record<string, { x: number; y: number }>,
  ids: string[],
  radius = 26
): SelectionBounds | null {
  const selected = ids.map((id) => devices[id]).filter(Boolean)
  if (selected.length === 0) return null

  let minX = Infinity
  let minY = Infinity
  let maxX = -Infinity
  let maxY = -Infinity

  for (const d of selected) {
    if (d.x - radius < minX) minX = d.x - radius
    if (d.y - radius < minY) minY = d.y - radius
    if (d.x + radius > maxX) maxX = d.x + radius
    if (d.y + radius > maxY) maxY = d.y + radius
  }

  const width = maxX - minX
  const height = maxY - minY

  return {
    minX,
    minY,
    maxX,
    maxY,
    width,
    height,
    centerX: minX + width / 2,
    centerY: minY + height / 2,
  }
}

export type AlignmentType = 'left' | 'center' | 'right' | 'top' | 'middle' | 'bottom'

/**
 * Tanlangan qurilmalarni tekislash (Alignment).
 * Yangilangan koordinatalar xaritasini qaytaradi { [devName]: { x, y } }.
 */
export function alignDevices(
  devices: Record<string, { x: number; y: number }>,
  ids: string[],
  type: AlignmentType,
  grid = 8
): Record<string, { x: number; y: number }> {
  const valid = ids.filter((id) => !!devices[id])
  if (valid.length <= 1) return {}

  const snap = (v: number) => Math.round(v / grid) * grid
  const xs = valid.map((id) => devices[id].x)
  const ys = valid.map((id) => devices[id].y)

  const minX = Math.min(...xs)
  const maxX = Math.max(...xs)
  const avgX = (minX + maxX) / 2

  const minY = Math.min(...ys)
  const maxY = Math.max(...ys)
  const avgY = (minY + maxY) / 2

  const result: Record<string, { x: number; y: number }> = {}

  for (const id of valid) {
    const cur = devices[id]
    let nx = cur.x
    let ny = cur.y

    switch (type) {
      case 'left':
        nx = snap(minX)
        break
      case 'center':
        nx = snap(avgX)
        break
      case 'right':
        nx = snap(maxX)
        break
      case 'top':
        ny = snap(minY)
        break
      case 'middle':
        ny = snap(avgY)
        break
      case 'bottom':
        ny = snap(maxY)
        break
    }

    result[id] = { x: nx, y: ny }
  }

  return result
}

/**
 * Tanlangan qurilmalarni bir tekis masofada taqsimlash (Distribute evenly).
 */
export function distributeDevices(
  devices: Record<string, { x: number; y: number }>,
  ids: string[],
  direction: 'horizontal' | 'vertical',
  grid = 8
): Record<string, { x: number; y: number }> {
  const valid = ids.filter((id) => !!devices[id])
  if (valid.length <= 2) return {}

  const snap = (v: number) => Math.round(v / grid) * grid
  const result: Record<string, { x: number; y: number }> = {}

  if (direction === 'horizontal') {
    const sorted = [...valid].sort((a, b) => devices[a].x - devices[b].x)
    const minX = devices[sorted[0]].x
    const maxX = devices[sorted[sorted.length - 1]].x
    const step = (maxX - minX) / (sorted.length - 1)

    sorted.forEach((id, idx) => {
      result[id] = {
        x: snap(minX + step * idx),
        y: devices[id].y,
      }
    })
  } else {
    const sorted = [...valid].sort((a, b) => devices[a].y - devices[b].y)
    const minY = devices[sorted[0]].y
    const maxY = devices[sorted[sorted.length - 1]].y
    const step = (maxY - minY) / (sorted.length - 1)

    sorted.forEach((id, idx) => {
      result[id] = {
        x: devices[id].x,
        y: snap(minY + step * idx),
      }
    })
  }

  return result
}
