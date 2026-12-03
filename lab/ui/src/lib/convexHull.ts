/**
 * 2D Convex Hull (Monotone Chain / Andrew's algorithm) va
 * nuqtalar klasteri atrofida silliq yumaloq Bézier konturini hisoblovchi geometriya moduli.
 */

export interface Point {
  x: number
  y: number
}

export interface BoundingBox {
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
 * 2D Vektorlar uchun yo'naltirilgan kesishma ko'paytmasi (Cross product).
 * > 0: o -> a -> b chapga burilish (CCW).
 * < 0: o -> a -> b o'ngga burilish (CW).
 * = 0: nuqtalar kollinear.
 */
export function crossProduct(o: Point, a: Point, b: Point): number {
  return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x)
}

/**
 * Nuqtalar orasidagi masofa.
 */
export function distance(a: Point, b: Point): number {
  return Math.hypot(b.x - a.x, b.y - a.y)
}

/**
 * Andrew's Monotone Chain 2D Convex Hull algoritmi. O(n log n).
 * Nuqtalar ro'yxatidan qavariq qobiq cho'qqilarini siklik tartibda qaytaradi.
 */
export function convexHull(points: Point[]): Point[] {
  if (!points || points.length === 0) return []

  // X bo'yicha (teng bo'lsa Y bo'yicha) tartiblash
  const sorted = [...points].sort((a, b) => (a.x === b.x ? a.y - b.y : a.x - b.x))

  // Dublikat nuqtalarni olib tashlash
  const uniq: Point[] = []
  for (const p of sorted) {
    if (!uniq.length || distance(p, uniq[uniq.length - 1]) > 1e-4) {
      uniq.push(p)
    }
  }

  if (uniq.length <= 2) return uniq

  // Pastki qobiq (Lower hull)
  const lower: Point[] = []
  for (const p of uniq) {
    while (lower.length >= 2 && crossProduct(lower[lower.length - 2], lower[lower.length - 1], p) <= 0) {
      lower.pop()
    }
    lower.push(p)
  }

  // Yuqori qobiq (Upper hull)
  const upper: Point[] = []
  for (let i = uniq.length - 1; i >= 0; i--) {
    const p = uniq[i]
    while (upper.length >= 2 && crossProduct(upper[upper.length - 2], upper[upper.length - 1], p) <= 0) {
      upper.pop()
    }
    upper.push(p)
  }

  // Oxirgi elementlar takrorlanmasligi uchun
  lower.pop()
  upper.pop()

  const hull = lower.concat(upper)
  return hull.length > 0 ? hull : uniq
}

/**
 * Nuqtalar klasterining geometrik chegaralari (AABB).
 */
export function getBounds(points: Point[]): BoundingBox {
  if (!points || points.length === 0) {
    return { minX: 0, minY: 0, maxX: 0, maxY: 0, width: 0, height: 0, centerX: 0, centerY: 0 }
  }
  let minX = Infinity
  let minY = Infinity
  let maxX = -Infinity
  let maxY = -Infinity

  for (const p of points) {
    if (p.x < minX) minX = p.x
    if (p.y < minY) minY = p.y
    if (p.x > maxX) maxX = p.x
    if (p.y > maxY) maxY = p.y
  }

  const width = Math.max(0, maxX - minX)
  const height = Math.max(0, maxY - minY)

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

/**
 * Nuqtalar to'plamining markaziy og'irlik nuqtasi (Centroid).
 */
export function getCentroid(points: Point[]): Point {
  if (!points || points.length === 0) return { x: 0, y: 0 }
  if (points.length === 1) return { x: points[0].x, y: points[0].y }
  if (points.length === 2) return { x: (points[0].x + points[1].x) / 2, y: (points[0].y + points[1].y) / 2 }

  let sx = 0
  let sy = 0
  for (const p of points) {
    sx += p.x
    sy += p.y
  }
  return { x: sx / points.length, y: sy / points.length }
}

/**
 * Nuqtaning ko'pburchak ichidaligini tekshirish (Ray-Casting algoritmi).
 */
export function pointInPolygon(point: Point, polygon: Point[]): boolean {
  if (polygon.length < 3) return false
  let inside = false
  for (let i = 0, j = polygon.length - 1; i < polygon.length; j = i++) {
    const xi = polygon[i].x, yi = polygon[i].y
    const xj = polygon[j].x, yj = polygon[j].y
    const intersect = ((yi > point.y) !== (yj > point.y)) &&
      (point.x < ((xj - xi) * (point.y - yi)) / (yj - yi || 1e-9) + xi)
    if (intersect) inside = !inside
  }
  return inside
}

/**
 * Aylana yoyini (Arc) kubik Bézier egri chiziqlari bilan yuqori aniqlikda ifodalash.
 * Har bir segment burchagi <= pi/2 qilib bo'linadi.
 */
export function arcToBeziers(cx: number, cy: number, r: number, startAngle: number, endAngle: number): string {
  let delta = endAngle - startAngle
  // Burchak burilishini (-PI, PI] oralig'iga keltirish
  while (delta > Math.PI) delta -= 2 * Math.PI
  while (delta < -Math.PI) delta += 2 * Math.PI

  if (Math.abs(delta) < 1e-6) return ''

  const steps = Math.max(1, Math.ceil(Math.abs(delta) / (Math.PI / 2)))
  const stepAngle = delta / steps
  let currentAngle = startAngle
  let pathStr = ''

  for (let i = 0; i < steps; i++) {
    const nextAngle = currentAngle + stepAngle
    const halfDelta = stepAngle / 2
    // Optimal cubic bezier arc factor: k = (4/3) * tan(theta / 4)
    const k = (4 / 3) * Math.tan(halfDelta / 2)

    const cos1 = Math.cos(currentAngle)
    const sin1 = Math.sin(currentAngle)
    const cos2 = Math.cos(nextAngle)
    const sin2 = Math.sin(nextAngle)

    const p1x = cx + r * cos1
    const p1y = cy + r * sin1
    const p2x = cx + r * cos2
    const p2y = cy + r * sin2

    const dir = Math.sign(stepAngle)
    const cp1x = p1x - k * r * sin1 * dir
    const cp1y = p1y + k * r * cos1 * dir
    const cp2x = p2x + k * r * sin2 * dir
    const cp2y = p2y - k * r * cos2 * dir

    pathStr += ` C ${cp1x.toFixed(2)} ${cp1y.toFixed(2)}, ${cp2x.toFixed(2)} ${cp2y.toFixed(2)}, ${p2x.toFixed(2)} ${p2y.toFixed(2)}`
    currentAngle = nextAngle
  }

  return pathStr
}

/**
 * 2 ta nuqta uchun yumaloq kapsula (Capsule/Stadium) SVG path'ini hisoblash.
 */
function generateCapsulePath(p1: Point, p2: Point, padding: number): string {
  const dx = p2.x - p1.x
  const dy = p2.y - p1.y
  const len = Math.hypot(dx, dy)

  if (len < 1e-4) {
    return generateCirclePath(p1, padding)
  }

  const nx = -dy / len
  const ny = dx / len
  const r = padding

  const a1x = p1.x + nx * r
  const a1y = p1.y + ny * r
  const a2x = p2.x + nx * r
  const a2y = p2.y + ny * r

  const b1x = p1.x - nx * r
  const b1y = p1.y - ny * r

  const p2Angle1 = Math.atan2(ny, nx)
  const p2Angle2 = Math.atan2(-ny, -nx)
  const p1Angle1 = Math.atan2(-ny, -nx)
  const p1Angle2 = Math.atan2(ny, nx)

  let d = `M ${a1x.toFixed(2)} ${a1y.toFixed(2)} L ${a2x.toFixed(2)} ${a2y.toFixed(2)}`
  d += arcToBeziers(p2.x, p2.y, r, p2Angle1, p2Angle2)
  d += ` L ${b1x.toFixed(2)} ${b1y.toFixed(2)}`
  d += arcToBeziers(p1.x, p1.y, r, p1Angle1, p1Angle2)
  d += ' Z'

  return d
}

/**
 * 1 ta nuqta uchun toza silliq aylana SVG path'ini hisoblash.
 */
function generateCirclePath(p: Point, r: number): string {
  // 4 ta kubik Bézier segmenti orqali ideal silliq aylana
  const k = r * 0.5522847498
  return [
    `M ${(p.x - r).toFixed(2)} ${p.y.toFixed(2)}`,
    `C ${(p.x - r).toFixed(2)} ${(p.y - k).toFixed(2)}, ${(p.x - k).toFixed(2)} ${(p.y - r).toFixed(2)}, ${p.x.toFixed(2)} ${(p.y - r).toFixed(2)}`,
    `C ${(p.x + k).toFixed(2)} ${(p.y - r).toFixed(2)}, ${(p.x + r).toFixed(2)} ${(p.y - k).toFixed(2)}, ${(p.x + r).toFixed(2)} ${p.y.toFixed(2)}`,
    `C ${(p.x + r).toFixed(2)} ${(p.y + k).toFixed(2)}, ${(p.x + k).toFixed(2)} ${(p.y + r).toFixed(2)}, ${p.x.toFixed(2)} ${(p.y + r).toFixed(2)}`,
    `C ${(p.x - k).toFixed(2)} ${(p.y + r).toFixed(2)}, ${(p.x - r).toFixed(2)} ${(p.y + k).toFixed(2)}, ${(p.x - r).toFixed(2)} ${p.y.toFixed(2)}`,
    'Z',
  ].join(' ')
}

/**
 * Nuqtalar to'plami atrofida silliq yumaloq Bézier konturini (Zone Path) generatsiya qilish.
 *
 * @param points Klasterdagi tugunlar/qurilmalar koordinatalari
 * @param padding Tashqi surilish (offset/chegara masofasi, sukut bo'yicha 38px)
 * @param radius Burchaklarni yumaloqlash radiusi (sukut bo'yicha padding bilan teng)
 * @returns SVG `path` d atributi uchun tayyor satr
 */
export function generateZonePath(points: Point[], padding = 38, radius = padding): string {
  if (!points || points.length === 0) return ''

  if (points.length === 1) {
    return generateCirclePath(points[0], padding)
  }

  const hull = convexHull(points)

  if (hull.length === 1) {
    return generateCirclePath(hull[0], padding)
  }

  if (hull.length === 2) {
    return generateCapsulePath(hull[0], hull[1], padding)
  }

  // 3 yoki undan ortiq cho'qqili qavariq qobiq
  const n = hull.length
  const centroid = getCentroid(hull)
  const actualRadius = Math.max(12, Math.min(padding, radius))

  // Har bir qovurg'a uchun tashqi normal vektorini hisoblash
  const normals: Point[] = []
  for (let i = 0; i < n; i++) {
    const p1 = hull[i]
    const p2 = hull[(i + 1) % n]
    const dx = p2.x - p1.x
    const dy = p2.y - p1.y
    const len = Math.hypot(dx, dy) || 1
    let candNx = -dy / len
    let candNy = dx / len

    // Markazdan tashqariga yo'nalganligini ta'minlash
    const mx = (p1.x + p2.x) / 2
    const my = (p1.y + p2.y) / 2
    if ((mx - centroid.x) * candNx + (my - centroid.y) * candNy < 0) {
      candNx = -candNx
      candNy = -candNy
    }
    normals.push({ x: candNx, y: candNy })
  }

  let d = ''
  for (let i = 0; i < n; i++) {
    const vi = hull[i]
    const nPrev = normals[(i - 1 + n) % n]
    const nCurr = normals[i]

    const startX = vi.x + nPrev.x * actualRadius
    const startY = vi.y + nPrev.y * actualRadius

    const startAngle = Math.atan2(nPrev.y, nPrev.x)
    const endAngle = Math.atan2(nCurr.y, nCurr.x)

    if (i === 0) {
      d += `M ${startX.toFixed(2)} ${startY.toFixed(2)}`
    } else {
      d += ` L ${startX.toFixed(2)} ${startY.toFixed(2)}`
    }

    // Har bir burchakda silliq kubik Bézier yoyi
    d += arcToBeziers(vi.x, vi.y, actualRadius, startAngle, endAngle)
  }

  d += ' Z'
  return d
}
