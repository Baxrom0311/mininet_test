import test from 'node:test'
import assert from 'node:assert/strict'

import {
  C_FIBER_KM_S,
  EARTH_RADIUS_KM,
  CITY_PRESETS,
  SUBSEA_CABLES,
  ANYCAST_NODES,
  GEO_BLUEPRINTS,
  haversineDistance,
  calculateFiberMetrics,
  projectEquirectangular,
  projectMercator,
  unprojectEquirectangular,
  generateCurvedGeoPath,
  resolveNearestAnycastPop,
  getUzbekistanBackboneBlueprint,
  getGlobalTier1Blueprint,
  getCityFtthGponBlueprint,
} from '../.test-build/geo.js'

test('Geo: Constants and city presets database', () => {
  assert.equal(C_FIBER_KM_S, 204192, 'Speed of light in silica fiber core must match 204,192 km/s')
  assert.equal(EARTH_RADIUS_KM, 6371, 'Earth radius should be 6,371 km')

  // Shaharlar mavjudligi
  assert.ok(CITY_PRESETS.tashkent, 'Tashkent city preset must exist')
  assert.equal(CITY_PRESETS.tashkent.asNumber, 'AS28513')
  assert.ok(CITY_PRESETS.samarkand, 'Samarkand city preset must exist')
  assert.ok(CITY_PRESETS.bukhara, 'Bukhara city preset must exist')
  assert.ok(CITY_PRESETS.frankfurt, 'Frankfurt city preset must exist')
  assert.equal(CITY_PRESETS.frankfurt.asNumber, 'AS6695')
  assert.ok(CITY_PRESETS.new_york, 'New York city preset must exist')
  assert.equal(CITY_PRESETS.new_york.asNumber, 'AS3356')
  assert.ok(CITY_PRESETS.tokyo, 'Tokyo city preset must exist')
  assert.equal(CITY_PRESETS.tokyo.asNumber, 'AS2914')
  assert.ok(CITY_PRESETS.singapore, 'Singapore city preset must exist')
})

test('Geo: Haversine distance calculations', () => {
  // Tashkent -> Samarkand: ~268 km haversine
  const distSam = haversineDistance(
    CITY_PRESETS.tashkent.lat,
    CITY_PRESETS.tashkent.lon,
    CITY_PRESETS.samarkand.lat,
    CITY_PRESETS.samarkand.lon
  )
  assert.ok(distSam > 250 && distSam < 290, `Tashkent-Samarkand distance should be ~268km, got ${distSam}`)

  // Tashkent -> Frankfurt: ~4700 km
  const distFra = haversineDistance(
    CITY_PRESETS.tashkent.lat,
    CITY_PRESETS.tashkent.lon,
    CITY_PRESETS.frankfurt.lat,
    CITY_PRESETS.frankfurt.lon
  )
  assert.ok(distFra > 4500 && distFra < 4900, `Tashkent-Frankfurt distance should be ~4700km, got ${distFra}`)

  // Nol masofa (aynan bitta nuqta)
  const zeroDist = haversineDistance(41.3, 69.2, 41.3, 69.2)
  assert.equal(zeroDist, 0)
})

test('Geo: Fiber metrics and propagation delay calculator', () => {
  const metrics = calculateFiberMetrics(
    CITY_PRESETS.tashkent.lat,
    CITY_PRESETS.tashkent.lon,
    CITY_PRESETS.samarkand.lat,
    CITY_PRESETS.samarkand.lon,
    'terrestrial'
  )

  assert.ok(metrics.cableKm > metrics.haversineKm, 'Cable distance must include terrain inflation (1.28x)')
  assert.ok(metrics.oneWayMs > 1 && metrics.oneWayMs < 3, `One-way delay should be ~1.7ms, got ${metrics.oneWayMs}`)
  assert.equal(metrics.rttMs, Number((metrics.oneWayMs * 2).toFixed(1)), 'RTT must be 2x one-way delay')
  assert.ok(metrics.formattedDelay.includes('ms RTT'))
  assert.ok(metrics.formattedDistance.includes('km'))

  // Subsea kabel inflatsiyasi (1.35x)
  const subseaMetrics = calculateFiberMetrics(
    CITY_PRESETS.new_york.lat,
    CITY_PRESETS.new_york.lon,
    CITY_PRESETS.london.lat,
    CITY_PRESETS.london.lon,
    'subsea'
  )
  assert.ok(subseaMetrics.cableKm > 6000, `Subsea cable should exceed 6000 km, got ${subseaMetrics.cableKm}`)
  assert.ok(subseaMetrics.rttMs > 60 && subseaMetrics.rttMs < 85, `Transatlantic RTT should be ~65-75ms, got ${subseaMetrics.rttMs}`)
})

test('Geo: Equirectangular and Mercator projection math', () => {
  const W = 1000
  const H = 500

  // (0, 0) koordinata xaritadagi markazga tushishi kerak
  const center = projectEquirectangular(0, 0, W, H)
  assert.equal(center.x, 500)
  assert.equal(center.y, 250)

  // Unprojection teskari tekshiruvi
  const unproj = unprojectEquirectangular(500, 250, W, H)
  assert.equal(Math.round(unproj.lat), 0)
  assert.equal(Math.round(unproj.lon), 0)

  // Web Mercator tekshiruvi
  const mercCenter = projectMercator(0, 0, W, H)
  assert.equal(mercCenter.x, 500)
  assert.ok(Math.abs(mercCenter.y - 250) < 5, 'Mercator center Y should be ~250')

  // Chegarali Ekvirektangulyar (Central Asia bounds)
  const caBounds = { minLat: 34, maxLat: 54, minLon: 48, maxLon: 86 }
  const caPoint = projectEquirectangular(41.3, 69.2, W, H, caBounds)
  assert.ok(caPoint.x > 0 && caPoint.x < W)
  assert.ok(caPoint.y > 0 && caPoint.y < H)
})

test('Geo: Subsea cable Bézier path generator', () => {
  const p1 = { x: 100, y: 100 }
  const p2 = { x: 500, y: 300 }

  const path = generateCurvedGeoPath(p1, p2, 0.2)
  assert.ok(path.startsWith('M 100'), `Path must start with M 100, got ${path}`)
  assert.ok(path.includes('Q'), 'Curved path must include quadratic Bézier curve command Q')

  // Waypoints bilan yo'l
  const waypoints = [{ x: 250, y: 180 }, { x: 380, y: 220 }]
  const multiPath = generateCurvedGeoPath(p1, p2, 0.2, waypoints)
  assert.ok(multiPath.startsWith('M 100'))
  assert.ok(multiPath.includes('250.0,180.0'))
})

test('Geo: Subsea cables catalog and BGP failover paths', () => {
  assert.ok(SUBSEA_CABLES.length >= 5)

  const tat14 = SUBSEA_CABLES.find((c) => c.code === 'TAT-14')
  assert.ok(tat14, 'TAT-14 cable must be present')
  assert.equal(tat14.medium, 'subsea')
  assert.ok(tat14.failoverRttMs > tat14.rttMs, 'Failover RTT must be higher than primary RTT')
  assert.ok(tat14.alternatePathName, 'Failover route must specify alternate path name')

  const silkRoad = SUBSEA_CABLES.find((c) => c.code === 'SILK-ROAD')
  assert.ok(silkRoad, 'Silk Road fiber must be present')
  assert.equal(silkRoad.fromCity, 'tashkent')
  assert.equal(silkRoad.toCity, 'frankfurt')
})

test('Geo: 1.1.1.1 BGP Anycast resolution and failover logic', () => {
  // Boshlang'ich holatda: Toshkent mijozi uchun eng yaqin Anycast POP Toshkent (2.1ms)
  const initial = resolveNearestAnycastPop('tashkent', ANYCAST_NODES)
  assert.ok(initial, 'Anycast resolution must succeed')
  assert.equal(initial.node.cityId, 'tashkent', 'Initial Anycast node for Tashkent client must be Tashkent Edge')
  assert.equal(initial.rttMs, 2.1)

  // Failover sinovi: Toshkent POP uzilganda (active: false)
  const modifiedNodes = ANYCAST_NODES.map((n) =>
    n.cityId === 'tashkent' ? { ...n, active: false } : n
  )

  const failover = resolveNearestAnycastPop('tashkent', modifiedNodes)
  assert.ok(failover, 'Failover Anycast resolution must succeed')
  assert.equal(failover.node.cityId, 'frankfurt', 'Next closest Anycast node must be Frankfurt Edge')
  assert.ok(failover.rttMs > 40 && failover.rttMs < 60, `Frankfurt Anycast RTT should be ~48ms, got ${failover.rttMs}`)
})

test('Geo: Internet Blueprints generation and structure', () => {
  // 1. O'zbekiston Milliy Magistrali
  const uzb = getUzbekistanBackboneBlueprint()
  assert.equal(uzb.name, 'uzbekistan_national_backbone')
  assert.ok(uzb.devices.r_uztel, 'UZTELECOM Core router must exist')
  assert.ok(uzb.devices.sw_uzix, 'UzIX Peering switch must exist')
  assert.ok(uzb.devices.r_sam, 'Samarkand router must exist')
  assert.ok(uzb.links.l_uztel_sam, 'Tashkent-Samarkand DWDM link must exist')
  assert.ok(uzb.links.l_uztel_fra, 'Tashkent-Frankfurt Silk Road link must exist')

  // 2. Global Tier-1 Transkontinental
  const g1 = getGlobalTier1Blueprint()
  assert.equal(g1.name, 'global_tier1_transcontinental')
  assert.ok(g1.devices.r_fra, 'DE-CIX Frankfurt must exist')
  assert.ok(g1.devices.r_nyc, 'Lumen New York must exist')
  assert.ok(g1.devices.r_tyo, 'NTT Tokyo must exist')
  assert.ok(g1.links.l_tat14, 'TAT-14 subsea link must exist')
  assert.ok(g1.links.l_faster, 'FASTER transpacific link must exist')

  // 3. Toshkent GPON / FTTH
  const gpon = getCityFtthGponBlueprint()
  assert.equal(gpon.name, 'tashkent_metro_gpon_ftth')
  assert.ok(gpon.devices.r_metro_core, 'Metro Core must exist')
  assert.ok(gpon.devices.r_bng, 'BNG must exist')
  assert.ok(gpon.devices.sw_olt, 'OLT must exist')
  assert.ok(gpon.devices.sw_split1, '1:16 Splitter must exist')
  assert.ok(gpon.devices.ont_res1, 'ONT subscriber must exist')
  assert.ok(gpon.devices.gnodeb_5g, '5G gNodeB base station must exist')

  // GEO_BLUEPRINTS katalogi
  assert.ok(GEO_BLUEPRINTS.uzbekistan_backbone)
  assert.ok(GEO_BLUEPRINTS.global_transcontinental)
  assert.ok(GEO_BLUEPRINTS.city_ftth_gpon)
})
