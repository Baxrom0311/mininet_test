import test from 'node:test'
import assert from 'node:assert/strict'

import {
  ROOT_SERVERS,
  TLD_REGISTRY,
  AS_ENTITIES,
  IXP_REGISTRY,
  SUBSEA_CABLES_CATALOG,
  GLOBAL_CITIES,
  ANYCAST_POPS_DATA,
  TLS_13_HANDSHAKE_STEPS,
  PACKET_JOURNEY_14_STEPS,
  traceDnsQuery,
  calculateBgpBestPath,
  calculateGlobalLatency,
  simulateAnycastRouting,
  generateMiniInternetProject,
} from '../.test-build/internetObservatory.js'

test('DNS Root Servers: 13 Root Clusters (A-M Anycast) Specifications', () => {
  assert.equal(ROOT_SERVERS.length, 13, 'There must be exactly 13 Root Server clusters A-M')

  const letters = ROOT_SERVERS.map((r) => r.letter)
  assert.deepEqual(
    letters,
    ['A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J', 'K', 'L', 'M'],
    'Letters must span A through M in order'
  )

  ROOT_SERVERS.forEach((root) => {
    assert.ok(root.operator && root.operator.length > 2, `Root ${root.letter} must have a valid operator`)
    assert.match(root.ipv4, /^\d{1,3}\.\d{1,3}\.\d{1,3}\.\d{1,3}$/, `Root ${root.letter} must have valid IPv4`)
    assert.ok(root.ipv6.includes(':'), `Root ${root.letter} must have valid IPv6`)
    assert.ok(root.anycastSites > 0, `Root ${root.letter} must have positive anycast site instances`)
    assert.ok(root.asn > 0, `Root ${root.letter} must have a registered ASN`)
  })

  // Specific key operators
  const aRoot = ROOT_SERVERS.find((r) => r.letter === 'A')
  assert.equal(aRoot.operator, 'Verisign')

  const kRoot = ROOT_SERVERS.find((r) => r.letter === 'K')
  assert.equal(kRoot.operator, 'RIPE NCC')

  const mRoot = ROOT_SERVERS.find((r) => r.letter === 'M')
  assert.equal(mRoot.operator, 'WIDE Project')
})

test('DNS TLD Registry & DNSSEC Support', () => {
  assert.ok(TLD_REGISTRY.uz, 'Must include ccTLD .uz')
  assert.ok(TLD_REGISTRY.com, 'Must include gTLD .com')
  assert.ok(TLD_REGISTRY.org, 'Must include gTLD .org')

  assert.equal(TLD_REGISTRY.uz.dnssec, true, '.uz must support DNSSEC')
  assert.equal(TLD_REGISTRY.com.dnssec, true, '.com must support DNSSEC')
  assert.ok(TLD_REGISTRY.uz.nameservers.length >= 2, '.uz must have redundant nameservers')
})

test('Recursive DNS Trace Engine & Step-by-Step Resolution Tree', () => {
  const result = traceDnsQuery('kun.uz', 'A')

  assert.equal(result.domain, 'kun.uz')
  assert.equal(result.qtype, 'A')
  assert.match(result.resolvedIp, /^\d{1,3}\.\d{1,3}\.\d{1,3}\.\d{1,3}$/)
  assert.equal(result.dnssecValidated, true)
  assert.ok(result.totalLatencyMs > 0)
  assert.equal(result.steps.length, 5, 'Must have 5 resolution steps (Stub, Root, TLD, Auth, DNSSEC)')

  // Check tiers in chronological sequence
  assert.equal(result.steps[0].tier, 'STUB')
  assert.equal(result.steps[1].tier, 'ROOT')
  assert.equal(result.steps[2].tier, 'TLD')
  assert.equal(result.steps[3].tier, 'AUTH')
  assert.equal(result.steps[4].tier, 'DNSSEC')

  // URL normalization test
  const normalizedResult = traceDnsQuery('https://google.com/search?q=test')
  assert.equal(normalizedResult.domain, 'google.com')
  assert.equal(normalizedResult.resolvedIp, '142.250.185.206')
})

test('Global BGP Best Path Selection (RFC 4271 & RPKI ROV)', () => {
  const candidates = [
    {
      peerName: 'Tier-1 Lumen',
      peerAsn: 3356,
      asPath: [3356, 15169],
      localPref: 200,
      med: 0,
      origin: 'IGP',
      type: 'eBGP',
      rpkiStatus: 'VALID',
    },
    {
      peerName: 'Tier-1 Arelion',
      peerAsn: 1299,
      asPath: [1299, 15169],
      localPref: 100,
      med: 0,
      origin: 'IGP',
      type: 'eBGP',
      rpkiStatus: 'VALID',
    },
    {
      peerName: 'Tier-1 Cogent (Route Hijacker)',
      peerAsn: 174,
      asPath: [174],
      localPref: 300, // Higher local_pref but INVALID RPKI
      med: 0,
      origin: 'IGP',
      type: 'eBGP',
      rpkiStatus: 'INVALID',
    },
  ]

  const evaluated = calculateBgpBestPath(candidates)
  assert.equal(evaluated.length, 3)

  // Cogent has INVALID RPKI, so it must NOT win despite high local_pref
  const cogent = evaluated.find((c) => c.peerAsn === 174)
  assert.equal(cogent.isBest, false, 'INVALID RPKI candidate must be rejected')

  // Lumen has LOCAL_PREF 200 and VALID RPKI, so it wins over Arelion (LOCAL_PREF 100)
  const lumen = evaluated.find((c) => c.peerAsn === 3356)
  assert.equal(lumen.isBest, true, 'Lumen must be selected as best path')
  assert.ok(lumen.decisionReason.includes('GʻOLIB'))

  // Test tie-breaking by AS_PATH when LOCAL_PREF and RPKI are equal
  const tieCandidates = [
    {
      peerName: 'Peer Long Path',
      peerAsn: 1001,
      asPath: [1001, 1002, 1003, 15169],
      localPref: 100,
      med: 0,
      origin: 'IGP',
      type: 'eBGP',
      rpkiStatus: 'VALID',
    },
    {
      peerName: 'Peer Short Path',
      peerAsn: 2001,
      asPath: [2001, 15169],
      localPref: 100,
      med: 0,
      origin: 'IGP',
      type: 'eBGP',
      rpkiStatus: 'VALID',
    },
  ]
  const tieEvaluated = calculateBgpBestPath(tieCandidates)
  assert.equal(tieEvaluated[0].peerAsn, 2001, 'Shortest AS_PATH must win tie-break')
  assert.equal(tieEvaluated[0].isBest, true)
})

test('Subsea Cables Catalog Specifications', () => {
  assert.ok(SUBSEA_CABLES_CATALOG.length >= 5, 'Must contain at least 5 major subsea cables')

  const marea = SUBSEA_CABLES_CATALOG.find((c) => c.id === 'marea')
  assert.ok(marea, 'MAREA cable must exist')
  assert.equal(marea.lengthKm, 6605)
  assert.equal(marea.designCapacityTbps, 200)
  assert.equal(marea.fiberPairs, 8)
  assert.ok(marea.landingPoints.some((p) => p.includes('Bilbao')))

  const dunant = SUBSEA_CABLES_CATALOG.find((c) => c.id === 'dunant')
  assert.ok(dunant, 'Dunant cable must exist')
  assert.equal(dunant.designCapacityTbps, 250)
  assert.equal(dunant.fiberPairs, 12)

  const smw5 = SUBSEA_CABLES_CATALOG.find((c) => c.id === 'smw5')
  assert.ok(smw5, 'SEA-ME-WE-5 cable must exist')
  assert.equal(smw5.lengthKm, 20000)

  const faster = SUBSEA_CABLES_CATALOG.find((c) => c.id === 'faster')
  assert.ok(faster, 'FASTER transpacific cable must exist')
  assert.equal(faster.designCapacityTbps, 60)
})

test('Global Latency & Speed of Light in Fiber Calculator (200,000 km/s)', () => {
  const calc = calculateGlobalLatency('tashkent', 'frankfurt')

  assert.equal(calc.cityA.id, 'tashkent')
  assert.equal(calc.cityB.id, 'frankfurt')
  assert.ok(calc.geodesicKm > 4000 && calc.geodesicKm < 5000, 'Geodesic distance between Tashkent and Frankfurt ~4600 km')
  assert.ok(calc.fiberRoutingKm > calc.geodesicKm, 'Fiber routing km must include detour factor (1.32x)')
  assert.equal(calc.speedKmPerSec, 200000, 'Speed of light in silica fiber must be 200,000 km/s')
  assert.ok(calc.propagationDelayOneWayMs > 25 && calc.propagationDelayOneWayMs < 35, 'One-way propagation delay ~30 ms')
  assert.ok(calc.rttMs > 50 && calc.rttMs < 75, 'RTT latency between Tashkent and Frankfurt ~55-70 ms')

  // Transatlantic calculation: London to New York
  const transatlantic = calculateGlobalLatency('london', 'new_york')
  assert.ok(transatlantic.rttMs > 60 && transatlantic.rttMs < 95, 'Transatlantic RTT ~65-85 ms')
  assert.ok(transatlantic.subseaPathSegments.some((s) => s.includes('Transatlantic')))
})

test('BGP Anycast Routing & Automatic PoP Failover', () => {
  // Baseline: Tashkent client reaches Tashkent PoP
  const res1 = simulateAnycastRouting('tashkent', [])
  assert.equal(res1.bestPop.id, 'tas', 'Client in Tashkent must route to Tashkent PoP')
  assert.ok(res1.bestRttMs < 20, 'Local PoP RTT should be under 20ms')

  // Simulate outage: Tashkent PoP is withdrawn from BGP
  const res2 = simulateAnycastRouting('tashkent', ['tas'])
  assert.notEqual(res2.bestPop.id, 'tas', 'Withdrawn PoP must not receive traffic')
  assert.ok(res2.bestPop.id === 'fra' || res2.bestPop.id === 'sin', 'Failover must route to next closest PoP')
  assert.ok(res2.explanation.includes('Failover'))
})

test('TLS 1.3 Handshake Sequence & Cryptography Specs', () => {
  assert.equal(TLS_13_HANDSHAKE_STEPS.length, 6, 'Must have 6 TLS 1.3 handshake phases')

  const step1 = TLS_13_HANDSHAKE_STEPS[0]
  assert.equal(step1.step, 1)
  assert.equal(step1.sender, 'CLIENT')
  assert.ok(step1.wireDetails.keyShareGroup.includes('X25519'))
  assert.ok(step1.wireDetails.ciphers.some((c) => c.includes('AES_128_GCM')))

  const step2 = TLS_13_HANDSHAKE_STEPS[1]
  assert.equal(step2.step, 2)
  assert.equal(step2.sender, 'SERVER')

  const step4 = TLS_13_HANDSHAKE_STEPS[3]
  assert.ok(step4.wireDetails.certificate.includes('secure.netlab.io'))
  assert.ok(step4.wireDetails.issuer.includes('Root'))

  const step6 = TLS_13_HANDSHAKE_STEPS[5]
  assert.ok(step6.wireDetails.ciphers.some((c) => c.includes('AES-256-GCM')))
})

test('Life of a Packet: 14-Step Timeline Architecture', () => {
  assert.equal(PACKET_JOURNEY_14_STEPS.length, 14, 'Must have exactly 14 sequential steps')

  const stepNumbers = PACKET_JOURNEY_14_STEPS.map((s) => s.step)
  assert.deepEqual(stepNumbers, [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14])

  const expectedLayers = ['L7', 'L7', 'L2', 'L2', 'L3', 'L2', 'L3', 'L1', 'L2', 'L3', 'L4', 'L7', 'L7', 'L7']
  const actualLayers = PACKET_JOURNEY_14_STEPS.map((s) => s.layer)
  assert.deepEqual(actualLayers, expectedLayers, 'Layers must match packet progression across L1-L7')

  PACKET_JOURNEY_14_STEPS.forEach((hop) => {
    assert.ok(hop.titleUz && hop.titleUz.length > 5)
    assert.ok(hop.location && hop.location.length > 3)
    assert.ok(hop.protocol && hop.protocol.length > 1)
    assert.ok(hop.headers && Object.keys(hop.headers).length > 0)
    assert.ok(hop.payloadSnippet && hop.payloadSnippet.length > 0)
    assert.ok(hop.delayMs >= 0)
    assert.ok(hop.explanationUz && hop.explanationUz.length > 10)
  })

  // Specific hop checkpoints
  assert.equal(PACKET_JOURNEY_14_STEPS[0].protocol, 'HTTPS / URL Parser')
  assert.equal(PACKET_JOURNEY_14_STEPS[2].protocol, 'ARP (Address Resolution Protocol)')
  assert.ok(PACKET_JOURNEY_14_STEPS[4].titleUz.includes('NAT'))
  assert.ok(PACKET_JOURNEY_14_STEPS[7].titleUz.includes('Transkontinental'))
  assert.ok(PACKET_JOURNEY_14_STEPS[8].titleUz.includes('IXP'))
  assert.ok(PACKET_JOURNEY_14_STEPS[10].titleUz.includes('Maglev'))
  assert.ok(PACKET_JOURNEY_14_STEPS[13].titleUz.includes('Javob'))
})

test('Mini-Internet Project Template Generator', () => {
  const project = generateMiniInternetProject()
  assert.equal(project.name, 'mini_internet_observatory')

  const devices = project.devices
  assert.ok(devices.client_pc, 'Must have client_pc')
  assert.ok(devices.home_router, 'Must have home_router')
  assert.ok(devices.isp_bng_uz, 'Must have isp_bng_uz')
  assert.ok(devices.tas_ix_peering, 'Must have tas_ix_peering')
  assert.ok(devices.root_dns_server, 'Must have root_dns_server')
  assert.ok(devices.tier1_lumen_as3356, 'Must have tier1_lumen_as3356')
  assert.ok(devices.de_cix_frankfurt, 'Must have de_cix_frankfurt')
  assert.ok(devices.cdn_edge_cloudflare, 'Must have cdn_edge_cloudflare')
  assert.ok(devices.origin_web_server, 'Must have origin_web_server')

  assert.ok(Object.keys(project.links).length >= 8, 'Must have at least 8 connecting links forming the mini internet')
})
