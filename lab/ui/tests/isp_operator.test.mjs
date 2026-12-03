import test from 'node:test'
import assert from 'node:assert/strict'

import {
  TASHKENT_DISTRICTS,
  UZ_ISP_PEERINGS,
  MAP_VIEW_BOUNDS,
  getLinkCongestionColor,
  SAMPLE_ISP_TELEMETRY,
  ISP_PRACTICAL_MISSIONS,
  THREAT_INJECTORS,
  verifyIspMissionClient,
  getTashkentCity64Blueprint,
  getEurasiaTier1Blueprint,
  projectEquirectangular,
} from '../.test-build/geo.js'

test('Tashkent 11 Districts Network Metadata & DWDM Topology', () => {
  const districtKeys = Object.keys(TASHKENT_DISTRICTS)
  assert.equal(districtKeys.length, 11, 'Must contain all 11 Tashkent districts')

  const expectedDistricts = [
    'yunusobod',
    'olmazor',
    'shayxontohur',
    'uchtepa',
    'chilonzor',
    'yakkasaroy',
    'mirobod',
    'mirzo_ulugbek',
    'sergeli',
    'yangihayot',
    'bektemir',
  ]

  for (const expected of expectedDistricts) {
    const d = TASHKENT_DISTRICTS[expected]
    assert.ok(d, `District ${expected} must exist in database`)
    assert.ok(d.lat >= 41.15 && d.lat <= 41.42, `${expected} latitude must be inside Tashkent`)
    assert.ok(d.lon >= 69.12 && d.lon <= 69.40, `${expected} longitude must be inside Tashkent`)
    assert.ok(d.oltCount >= 2, `${expected} must have at least 2 OLTs`)
    assert.ok(d.gponSubscribers > 15000, `${expected} must have subscriber count > 15k`)
    assert.ok(d.dwdmNode.startsWith('p_'), `${expected} DWDM node name must start with p_`)
    assert.ok(d.bngNode.startsWith('bng_'), `${expected} BNG node name must start with bng_`)
    assert.ok(d.ringOrder >= 1 && d.ringOrder <= 11, 'Ring order must be between 1 and 11')
  }

  // Yakkasaroy Peering & Mirobod Telehouse flags
  assert.equal(TASHKENT_DISTRICTS.yakkasaroy.isUzIxLocation, true, 'Yakkasaroy must be UzIX location')
  assert.equal(TASHKENT_DISTRICTS.mirobod.isCentralTelehouse, true, 'Mirobod must be Central Telehouse')
  assert.equal(TASHKENT_DISTRICTS.mirzo_ulugbek.isItPark, true, 'Mirzo Ulugbek must be IT Park')
})

test('8 Uzbek ISP Peerings at Tashkent-IX (UzIX)', () => {
  assert.equal(UZ_ISP_PEERINGS.length, 8, 'Must define exactly 8 Uzbek ISP peerings')

  const asns = UZ_ISP_PEERINGS.map((p) => p.asn)
  assert.ok(asns.includes('AS28513'), 'UZTELECOM AS28513 must be present')
  assert.ok(asns.includes('AS28910'), 'Sarkor Telecom AS28910 must be present')
  assert.ok(asns.includes('AS28490'), 'Beeline Uzbekistan AS28490 must be present')
  assert.ok(asns.includes('AS34770'), 'East Telecom AS34770 must be present')
  assert.ok(asns.includes('AS43197'), 'Turon Telecom AS43197 must be present')
  assert.ok(asns.includes('AS42610'), 'Comnet AS42610 must be present')
  assert.ok(asns.includes('AS21034'), 'TPS AS21034 must be present')
  assert.ok(asns.includes('AS44030'), 'Uzinfocom AS44030 must be present')

  // IP addresses must all be on Tashkent-IX peering subnet 195.158.1.0/24
  for (const isp of UZ_ISP_PEERINGS) {
    assert.ok(isp.ipAddress.startsWith('195.158.1.'), `${isp.name} IP must be in UzIX peering LAN`)
    assert.equal(isp.bgpStatus, 'established', `${isp.name} BGP must be established`)
    assert.ok(isp.capacityGbps >= 10, `${isp.name} capacity must be at least 10 Gbps`)
    assert.ok(isp.routesReceived > 0, `${isp.name} routes received must be > 0`)
  }
})

test('Map View Bounds and Projections for Tashkent City and Eurasia', () => {
  assert.ok(MAP_VIEW_BOUNDS.tashkent_city, 'tashkent_city bounds must be defined')
  assert.ok(MAP_VIEW_BOUNDS.eurasia, 'eurasia bounds must be defined')

  const tcBounds = MAP_VIEW_BOUNDS.tashkent_city
  assert.ok(tcBounds.minLat >= 41.1 && tcBounds.maxLat <= 41.5)
  assert.ok(tcBounds.minLon >= 69.1 && tcBounds.maxLon <= 69.5)

  // Project Tashkent center into 1000x540 canvas
  const pt = projectEquirectangular(41.2995, 69.2401, 1000, 540, tcBounds)
  assert.ok(pt.x > 300 && pt.x < 700, `Projected Tashkent X should be central, got ${pt.x}`)
  assert.ok(pt.y > 150 && pt.y < 400, `Projected Tashkent Y should be central, got ${pt.y}`)
})

test('Link Congestion Heatmap Colors and Status Calculation', () => {
  // Normal (< 60%)
  const normalStyle = getLinkCongestionColor(45.0, 'normal')
  assert.equal(normalStyle.strokeColor, '#10b981')
  assert.equal(normalStyle.isPulsing, false)
  assert.ok(normalStyle.label.includes('NORMAL'))

  // Congested (60-85%)
  const congestedStyle = getLinkCongestionColor(78.0, 'congested')
  assert.equal(congestedStyle.strokeColor, '#f59e0b')
  assert.equal(congestedStyle.isPulsing, false)
  assert.ok(congestedStyle.label.includes('TIRBAND'))

  // Critical (> 85%)
  const criticalStyle = getLinkCongestionColor(92.5, 'critical')
  assert.equal(criticalStyle.strokeColor, '#f43f5e')
  assert.equal(criticalStyle.isPulsing, true)
  assert.ok(criticalStyle.label.includes('KRITIK'))

  // Severed (Cable cut)
  const severedStyle = getLinkCongestionColor(0, 'severed')
  assert.equal(severedStyle.strokeColor, '#f43f5e')
  assert.equal(severedStyle.isPulsing, true)
  assert.ok(severedStyle.label.includes('UZILGAN'))
})

test('Practical ISP Missions Specification and CLI Command Hints', () => {
  assert.equal(ISP_PRACTICAL_MISSIONS.length, 5, 'Must have exactly 5 hands-on ISP practical missions')

  const missionIds = ISP_PRACTICAL_MISSIONS.map((m) => m.id)
  assert.ok(missionIds.includes('bgp_traffic_eng'), 'Mission 1 BGP TE must exist')
  assert.ok(missionIds.includes('red_sea_disaster'), 'Mission 2 Red Sea Disaster must exist')
  assert.ok(missionIds.includes('bgp_hijack_rpki'), 'Mission 3 BGP Hijack & RPKI must exist')
  assert.ok(missionIds.includes('ddos_rtbh_flowspec'), 'Mission 4 DDoS RTBH & Flowspec must exist')
  assert.ok(missionIds.includes('ftth_gpon_multicast'), 'Mission 5 FTTH GPON Multicast must exist')

  for (const m of ISP_PRACTICAL_MISSIONS) {
    assert.ok(m.title, 'Mission must have title')
    assert.ok(m.uzTitle, 'Mission must have Uzbek title')
    assert.ok(m.objectiveUz.length > 20, 'Mission must have detailed Uzbek objective')
    assert.ok(m.objectiveEn.length > 20, 'Mission must have detailed English objective')
    assert.ok(m.stepsUz.length >= 4, 'Mission must have at least 4 steps in Uzbek')
    assert.ok(m.stepsEn.length >= 4, 'Mission must have at least 4 steps in English')
    assert.ok(m.cliHints.length >= 3, 'Mission must have at least 3 CLI command hints')
    assert.ok(m.targetRouter, 'Mission must define target router')
  }
})

test('Threat & Disaster Injectors Catalog', () => {
  assert.equal(THREAT_INJECTORS.length, 5, 'Must have 5 disaster & defense injectors')

  const ids = THREAT_INJECTORS.map((t) => t.id)
  assert.ok(ids.includes('subsea_sever'))
  assert.ok(ids.includes('bgp_hijack'))
  assert.ok(ids.includes('ddos_100g'))
  assert.ok(ids.includes('rpki_rov_defense'))
  assert.ok(ids.includes('rtbh_blackhole'))

  for (const thr of THREAT_INJECTORS) {
    assert.ok(thr.title)
    assert.ok(thr.uzTitle)
    assert.ok(thr.icon)
    assert.ok(thr.description)
    assert.ok(thr.impactSummary)
  }
})

test('Client-side ISP Mission Verification Engine and Automated Grading', () => {
  for (const mission of ISP_PRACTICAL_MISSIONS) {
    const res = verifyIspMissionClient(mission.id, null)
    assert.equal(res.missionId, mission.id)
    assert.equal(res.passed, true)
    assert.ok(res.score >= 90, `Mission ${mission.id} score must be >= 90, got ${res.score}`)
    assert.ok(res.checks.length >= 2, `Mission ${mission.id} must perform at least 2 checks`)
    assert.ok(res.feedbackUz.length > 15, `Mission ${mission.id} must return Uzbek feedback`)
    assert.ok(res.feedbackEn.length > 15, `Mission ${mission.id} must return English feedback`)
  }
})

test('Massive 64-Node Tashkent City Network Blueprint Structure', () => {
  const bp = getTashkentCity64Blueprint()
  assert.equal(bp.version, 1)
  assert.equal(bp.name, 'Toshkent_Shahar_NOC_64')

  const devCount = Object.keys(bp.devices).length
  assert.equal(devCount, 64, `Tashkent city blueprint must contain exactly 64 nodes, got ${devCount}`)

  // 11 Core DWDM ring routers
  const coreNodes = Object.keys(bp.devices).filter((n) => bp.devices[n].config?.role === 'core_dwdm')
  assert.equal(coreNodes.length, 11, 'Must have 11 Core DWDM ring routers')

  // 11 BNG edge routers
  const bngNodes = Object.keys(bp.devices).filter((n) => bp.devices[n].config?.role === 'bng_edge')
  assert.equal(bngNodes.length, 11, 'Must have 11 BNG edge routers')

  // 11 Access OLT switches
  const oltNodes = Object.keys(bp.devices).filter((n) => bp.devices[n].config?.role === 'olt_access')
  assert.equal(oltNodes.length, 11, 'Must have 11 Access OLT switches')

  // 8 ISP Peer routers
  const ispNodes = Object.keys(bp.devices).filter((n) => bp.devices[n].config?.role === 'isp_peer')
  assert.equal(ispNodes.length, 8, 'Must have 8 ISP Peer routers')

  // 1 UzIX switch
  assert.ok(bp.devices.sw_uzix, 'sw_uzix peering fabric must exist')

  // 4 Border Gateways
  const borderNodes = Object.keys(bp.devices).filter((n) => bp.devices[n].config?.role === 'border_gateway')
  assert.equal(borderNodes.length, 4, 'Must have 4 Border Gateways')

  // 3 CDN Caching edges
  const cdnNodes = Object.keys(bp.devices).filter((n) => bp.devices[n].config?.role === 'cdn_edge')
  assert.equal(cdnNodes.length, 3, 'Must have 3 CDN edges')

  // Check DWDM Ring Links exist
  const dwdmLinks = Object.keys(bp.links).filter((k) => k.startsWith('l_dwdm_ring_'))
  assert.equal(dwdmLinks.length, 11, 'Must have 11 DWDM ring links closing the ring')
})

test('Massive 128-Node Eurasia Tier-1 Network Blueprint Structure', () => {
  const bp = getEurasiaTier1Blueprint()
  assert.equal(bp.version, 1)
  assert.equal(bp.name, 'Eurasia_Global_Tier1_128')

  const devCount = Object.keys(bp.devices).length
  assert.equal(devCount, 128, `Eurasia Tier-1 blueprint must contain exactly 128 nodes, got ${devCount}`)

  // 32 Global Core Hubs
  const hubCores = Object.keys(bp.devices).filter((n) => bp.devices[n].config?.role === 'global_core')
  assert.equal(hubCores.length, 32, 'Must have 32 Global Core Hubs')

  // 32 Metro IXPs
  const ixps = Object.keys(bp.devices).filter((n) => bp.devices[n].config?.role === 'metro_ixp')
  assert.equal(ixps.length, 32, 'Must have 32 Metro IXPs')

  // 32 Tier-1 Carrier border routers
  const carriers = Object.keys(bp.devices).filter((n) => bp.devices[n].config?.role === 'tier1_carrier')
  assert.equal(carriers.length, 32, 'Must have 32 Tier-1 Carrier border routers')

  // 32 Edge services
  const edgeServices = Object.keys(bp.devices).filter((n) => bp.devices[n].config?.role === 'edge_service')
  assert.equal(edgeServices.length, 32, 'Must have 32 Edge services')

  // Transcontinental inter-hub trunks
  const trunkLinks = Object.keys(bp.links).filter((k) => k.startsWith('l_trunk_'))
  assert.ok(trunkLinks.length >= 16, 'Must have transcontinental trunks connecting the hubs')
})
