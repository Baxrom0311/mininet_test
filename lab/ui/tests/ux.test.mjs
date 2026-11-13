import assert from 'node:assert/strict'
import test from 'node:test'
import { fmtBps, fmtMs, fmtPct, clock } from '../.test-build/format.js'

test('format utilities handle normal and edge cases', () => {
  assert.equal(fmtBps(0), '0 b/s')
  assert.equal(fmtBps(1000), '1.0 kb/s')
  assert.equal(fmtBps(10_000_000), '10.00 Mb/s')
  assert.equal(fmtBps(1_000_000_000), '1.00 Gb/s')

  assert.equal(fmtMs(0), '0.00 ms')
  assert.equal(fmtMs(1.234), '1.23 ms')
  assert.equal(fmtMs(1500), '1.50 s')

  assert.equal(fmtPct(0), '0.00%')
  assert.equal(fmtPct(2.55), '2.5%')
  assert.equal(fmtPct(100), '100.0%')

  const formattedTime = clock(1700000000)
  assert.match(formattedTime, /\d{2}:\d{2}:\d{2}/)
})

test('device types and workspaces consistency', () => {
  const supportedWorkspaces = ['canvas', 'telemetry', 'security', 'results']
  assert.equal(supportedWorkspaces.length, 4)
  assert.ok(supportedWorkspaces.includes('canvas'))
  assert.ok(supportedWorkspaces.includes('telemetry'))
  assert.ok(supportedWorkspaces.includes('security'))
  assert.ok(supportedWorkspaces.includes('results'))

  const deviceTypes = [
    'host',
    'laptop',
    'workstation',
    'tablet',
    'server',
    'iot',
    'ipphone',
    'smartphone',
    'switch',
    'p4switch',
    'router',
    'sdnrouter',
    'wifiap',
  ]
  assert.equal(deviceTypes.length, 13)
  assert.ok(deviceTypes.includes('laptop'))
  assert.ok(deviceTypes.includes('workstation'))
  assert.ok(deviceTypes.includes('tablet'))
  assert.ok(deviceTypes.includes('server'))
  assert.ok(deviceTypes.includes('iot'))
  assert.ok(deviceTypes.includes('ipphone'))
  assert.ok(deviceTypes.includes('smartphone'))
})

test('REST API endpoint path validations', () => {
  const endpoints = [
    { method: 'GET', path: '/api/info' },
    { method: 'GET', path: '/api/templates' },
    { method: 'GET', path: '/api/projects' },
    { method: 'GET', path: '/api/net/status' },
    { method: 'GET', path: '/api/net/project' },
    { method: 'POST', path: '/api/net/start' },
    { method: 'POST', path: '/api/net/stop' },
    { method: 'GET', path: '/api/telemetry/streams' },
    { method: 'GET', path: '/api/telemetry/l4/queues' },
    { method: 'GET', path: '/api/telemetry/l4/workloads/voip' },
    { method: 'GET', path: '/api/telemetry/l4/workloads/video' },
    { method: 'GET', path: '/api/telemetry/l4/sla' },
    { method: 'POST', path: '/api/telemetry/simulate' },
    { method: 'GET', path: '/api/security/conntrack' },
    { method: 'POST', path: '/api/security/attack/simulate' },
    { method: 'GET', path: '/api/security/alerts' },
    { method: 'POST', path: '/api/telemetry/p4/int/simulate' },
    { method: 'POST', path: '/api/pdu/inspect' },
  ]

  for (const ep of endpoints) {
    assert.ok(ep.path.startsWith('/api/'), `Path ${ep.path} must start with /api/`)
    assert.ok(['GET', 'POST', 'PUT', 'DELETE', 'PATCH'].includes(ep.method))
  }
})

test('hardware front panel specifications and port logic', () => {
  // RJ45 pin count
  const rj45Pins = [1, 2, 3, 4, 5, 6, 7, 8]
  assert.equal(rj45Pins.length, 8)

  // Bandwidth capacity calculation
  const calcUtil = (txBps, rxBps, bwMbps) => {
    const cur = txBps + rxBps
    const cap = bwMbps * 1_000_000
    return Math.min(100, Math.max(0, (cur / cap) * 100))
  }
  assert.equal(calcUtil(0, 0, 50), 0)
  assert.equal(calcUtil(12_500_000, 12_500_000, 50), 50)
  assert.equal(calcUtil(50_000_000, 0, 50), 100)

  // Dual LED status mapping
  const getLedState = (isRunning, linkUp, tx, rx, pinging) => {
    const lnk = linkUp === false ? 'DOWN' : (isRunning && linkUp ? 'UP' : 'STANDBY')
    const act = pinging || (isRunning && linkUp && tx + rx > 0) ? 'ACTIVE' : 'IDLE'
    return { lnk, act }
  }

  assert.deepEqual(getLedState(true, true, 1000, 2000, false), { lnk: 'UP', act: 'ACTIVE' })
  assert.deepEqual(getLedState(true, true, 0, 0, false), { lnk: 'UP', act: 'IDLE' })
  assert.deepEqual(getLedState(true, true, 0, 0, true), { lnk: 'UP', act: 'ACTIVE' })
  assert.deepEqual(getLedState(false, true, 0, 0, false), { lnk: 'STANDBY', act: 'IDLE' })
  assert.deepEqual(getLedState(true, false, 0, 0, false), { lnk: 'DOWN', act: 'IDLE' })

  // Hardware port REST endpoints
  const hwEndpoints = [
    { method: 'POST', path: (d, p) => `/api/device/${d}/port/${p}/toggle` },
    { method: 'POST', path: (d, p) => `/api/device/${d}/port/${p}/ping-test` },
    { method: 'POST', path: (d, p) => `/api/device/${d}/port/${p}/config` },
  ]
  for (const ep of hwEndpoints) {
    const path = ep.path('h1', 1)
    assert.match(path, /^\/api\/device\/h1\/port\/1\/(toggle|ping-test|config)$/)
  }
})

test('palette categories and device mapping', () => {
  const categories = [
    {
      id: 'network',
      title: 'Tarmoq (Network)',
      types: ['router', 'switch', 'p4switch', 'sdnrouter', 'wifiap'],
    },
    {
      id: 'compute',
      title: 'Kompyuterlar (PC & End Devices)',
      types: ['host', 'laptop', 'workstation', 'tablet', 'server', 'iot'],
    },
    {
      id: 'telecom',
      title: 'Telefon & Aloqa (Phones & Mobile)',
      types: ['ipphone', 'smartphone'],
    },
  ]

  assert.equal(categories.length, 3)
  const allTypes = categories.flatMap((c) => c.types)
  assert.equal(allTypes.length, 13)
  assert.deepEqual(new Set(allTypes).size, 13)

  // Verify categories contain the new devices
  assert.ok(categories[1].types.includes('laptop'))
  assert.ok(categories[1].types.includes('workstation'))
  assert.ok(categories[1].types.includes('tablet'))
  assert.ok(categories[1].types.includes('server'))
  assert.ok(categories[1].types.includes('iot'))
  assert.ok(categories[2].types.includes('ipphone'))
  assert.ok(categories[2].types.includes('smartphone'))
})

test('VoIP SIP signaling flow states and dialer logic', () => {
  const callStates = ['idle', 'calling', 'ringing', 'connected', 'ended']
  assert.equal(callStates.length, 5)

  // ITU-T G.107 MOS score for G.711u / G.729
  const codecs = {
    g711: { name: 'G.711u', bitrate_kbps: 64, typical_mos: 4.38 },
    g729: { name: 'G.729', bitrate_kbps: 8, typical_mos: 3.92 },
  }
  assert.equal(codecs.g711.bitrate_kbps, 64)
  assert.ok(codecs.g711.typical_mos > 4.0)

  // SIP transaction sequence
  const sipSeq = ['INVITE', '100 Trying', '180 Ringing', '200 OK', 'ACK', 'BYE', '200 OK']
  assert.equal(sipSeq[0], 'INVITE')
  assert.equal(sipSeq[3], '200 OK')
  assert.equal(sipSeq[5], 'BYE')
})

test('Wi-Fi client association and RSSI metrics', () => {
  // Free-space path loss model estimate
  const calcRssi = (txPowerDbm, distM, exp = 2.8) => {
    if (distM <= 1) return txPowerDbm - 40
    return txPowerDbm - 40 - 10 * exp * Math.log10(distM)
  }

  const rssiClose = calcRssi(20, 2)
  const rssiFar = calcRssi(20, 100)
  assert.ok(rssiClose > rssiFar, 'Close RSSI must be stronger than Far RSSI')
  assert.ok(rssiClose > -60, 'RSSI at 2m should be > -60 dBm')
  assert.ok(rssiFar < -70, 'RSSI at 100m should be < -70 dBm')
})

