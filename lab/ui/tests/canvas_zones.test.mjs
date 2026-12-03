import assert from 'node:assert/strict'
import test from 'node:test'
import {
  convexHull,
  crossProduct,
  getBounds,
  getCentroid,
  pointInPolygon,
  generateZonePath,
} from '../.test-build/convexHull.js'
import {
  computeMarqueeRect,
  isDeviceInMarquee,
  findDevicesInMarquee,
  alignDevices,
  distributeDevices,
  getSelectionBounds,
} from '../.test-build/marquee.js'

test('convexHull: Andrew Monotone Chain 2D algorithm edge and normal cases', () => {
  // 1. Bo'sh to'plam
  assert.deepEqual(convexHull([]), [])

  // 2. Bitta nuqta
  const p1 = [{ x: 50, y: 50 }]
  assert.deepEqual(convexHull(p1), p1)

  // 3. Ikkita nuqta
  const p2 = [{ x: 10, y: 20 }, { x: 80, y: 90 }]
  assert.equal(convexHull(p2).length, 2)

  // 4. Dublikat nuqtalar
  const dupes = [{ x: 15, y: 15 }, { x: 15, y: 15 }, { x: 15, y: 15 }]
  assert.equal(convexHull(dupes).length, 1)

  // 5. Bir chiziqdagi (kollinear) nuqtalar
  const collinear = [
    { x: 0, y: 0 },
    { x: 10, y: 10 },
    { x: 20, y: 20 },
    { x: 30, y: 30 },
  ]
  const colHull = convexHull(collinear)
  assert.equal(colHull.length, 2)
  assert.deepEqual(colHull[0], { x: 0, y: 0 })
  assert.deepEqual(colHull[1], { x: 30, y: 30 })

  // 6. Ko'p nuqtali qavariq qobiq
  const cluster = [
    { x: 100, y: 100 },
    { x: 300, y: 100 },
    { x: 300, y: 300 },
    { x: 100, y: 300 },
    { x: 200, y: 200 }, // Ichki nuqta
    { x: 150, y: 150 }, // Ichki nuqta
  ]
  const hull = convexHull(cluster)
  assert.equal(hull.length, 4)
  // Ichki nuqtalar qobiqqa kirmasligi kerak
  assert.ok(!hull.some((p) => p.x === 200 && p.y === 200))
  assert.ok(!hull.some((p) => p.x === 150 && p.y === 150))
})

test('crossProduct and pointInPolygon verification', () => {
  const o = { x: 0, y: 0 }
  const a = { x: 10, y: 0 }
  const b = { x: 10, y: 10 }
  assert.ok(crossProduct(o, a, b) > 0) // CCW
  assert.ok(crossProduct(o, b, a) < 0) // CW

  const square = [
    { x: 0, y: 0 },
    { x: 100, y: 0 },
    { x: 100, y: 100 },
    { x: 0, y: 100 },
  ]
  assert.ok(pointInPolygon({ x: 50, y: 50 }, square))
  assert.ok(!pointInPolygon({ x: 150, y: 50 }, square))
  assert.ok(!pointInPolygon({ x: -10, y: 50 }, square))
})

test('getBounds and getCentroid geometric calculations', () => {
  const pts = [
    { x: 10, y: 20 },
    { x: 50, y: 80 },
    { x: 30, y: 50 },
  ]
  const bounds = getBounds(pts)
  assert.equal(bounds.minX, 10)
  assert.equal(bounds.minY, 20)
  assert.equal(bounds.maxX, 50)
  assert.equal(bounds.maxY, 80)
  assert.equal(bounds.width, 40)
  assert.equal(bounds.height, 60)
  assert.equal(bounds.centerX, 30)
  assert.equal(bounds.centerY, 50)

  const centroid = getCentroid(pts)
  assert.equal(centroid.x, 30)
  assert.equal(centroid.y, 50)
})

test('generateZonePath creates smooth rounded SVG Bézier paths', () => {
  // Bo'sh
  assert.equal(generateZonePath([]), '')

  // 1 nuqta -> Aylana (M ... C ... Z)
  const path1 = generateZonePath([{ x: 100, y: 100 }], 35)
  assert.ok(path1.startsWith('M'))
  assert.ok(path1.includes('C'))
  assert.ok(path1.endsWith('Z'))

  // 2 nuqta -> Kapsula (M ... C ... L ... Z)
  const path2 = generateZonePath([{ x: 100, y: 100 }, { x: 250, y: 100 }], 40)
  assert.ok(path2.startsWith('M'))
  assert.ok(path2.includes('L'))
  assert.ok(path2.includes('C'))
  assert.ok(path2.endsWith('Z'))

  // 3+ nuqta -> Silliq Bézier qavariq qobiq konturi
  const path3 = generateZonePath([
    { x: 100, y: 100 },
    { x: 300, y: 100 },
    { x: 200, y: 280 },
  ], 38)
  assert.ok(path3.startsWith('M'))
  assert.ok(path3.includes('C'))
  assert.ok(path3.includes('L'))
  assert.ok(path3.endsWith('Z'))
})

test('computeMarqueeRect handles any drag direction properly', () => {
  // Chap-yuqoridan o'ng-pastga
  const r1 = computeMarqueeRect({ x: 50, y: 50 }, { x: 150, y: 200 })
  assert.deepEqual(r1, { x: 50, y: 50, width: 100, height: 150 })

  // O'ng-pastdan chap-yuqoriga (teskari tortish)
  const r2 = computeMarqueeRect({ x: 200, y: 300 }, { x: 80, y: 120 })
  assert.deepEqual(r2, { x: 80, y: 120, width: 120, height: 180 })
})

test('isDeviceInMarquee and findDevicesInMarquee hit-testing', () => {
  const devices = {
    h1: { x: 100, y: 100 },
    h2: { x: 200, y: 100 },
    s1: { x: 150, y: 250 },
    r1: { x: 500, y: 500 },
  }

  // h1 va h2 ni o'z ichiga oluvchi to'rtburchak
  const rect1 = { x: 80, y: 80, width: 150, height: 50 }
  const found1 = findDevicesInMarquee(devices, rect1, { mode: 'intersects', deviceRadius: 26 })
  assert.ok(found1.includes('h1'))
  assert.ok(found1.includes('h2'))
  assert.ok(!found1.includes('s1'))
  assert.ok(!found1.includes('r1'))

  // Kichik tasodifiy bosish (< 3px) e'tiborga olinmasligi kerak
  const tiny = { x: 100, y: 100, width: 1, height: 2 }
  assert.deepEqual(findDevicesInMarquee(devices, tiny), [])

  // Single device radius hit-test
  assert.ok(isDeviceInMarquee(devices.h1, { x: 120, y: 100, width: 50, height: 50 }, { mode: 'intersects', deviceRadius: 26 }))
  assert.ok(!isDeviceInMarquee(devices.h1, { x: 150, y: 150, width: 50, height: 50 }, { mode: 'intersects', deviceRadius: 26 }))
})

test('alignDevices and distributeDevices alignment mechanics', () => {
  const devices = {
    d1: { x: 100, y: 100 },
    d2: { x: 160, y: 220 },
    d3: { x: 300, y: 180 },
  }

  // Chapga tekislash (Left)
  const leftAligned = alignDevices(devices, ['d1', 'd2', 'd3'], 'left', 8)
  assert.equal(leftAligned.d1.x, 104)
  assert.equal(leftAligned.d2.x, 104)
  assert.equal(leftAligned.d3.x, 104)

  // Yuqoriga tekislash (Top)
  const topAligned = alignDevices(devices, ['d1', 'd2', 'd3'], 'top', 8)
  assert.equal(topAligned.d1.y, topAligned.d2.y)
  assert.equal(topAligned.d2.y, topAligned.d3.y)

  // Gorizontal bir tekis taqsimlash (Distribute horizontal)
  const distributed = distributeDevices(devices, ['d1', 'd2', 'd3'], 'horizontal', 8)
  assert.equal(distributed.d1.x, 104) // snap(100) -> 104
  assert.equal(distributed.d3.x, 304) // snap(300) -> 304
  // O'rtadagi element taxminan 200 atrofida bo'lishi kerak
  assert.ok(Math.abs(distributed.d2.x - 204) <= 8)

  const bounds = getSelectionBounds(devices, ['d1', 'd2', 'd3'], 26)
  assert.ok(bounds !== null)
  assert.ok(bounds.width > 200)
  assert.ok(bounds.height > 100)
})
