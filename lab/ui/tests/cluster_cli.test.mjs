import assert from 'node:assert/strict'
import test from 'node:test'
import {
  parsePingOutput,
  groupDevicesByType,
  filterDeviceResults,
  formatClusterReport,
} from '../.test-build/clusterCli.js'

test('groupDevicesByType categorizes routers, switches, hosts properly', () => {
  const devices = {
    r1: { type: 'router' },
    r2: { type: 'sdnrouter' },
    s1: { type: 'switch' },
    s2: { type: 'p4switch' },
    ap1: { type: 'wifiap' },
    pc1: { type: 'host' },
    lap1: { type: 'laptop' },
    ws1: { type: 'workstation' },
    tab1: { type: 'tablet' },
    srv1: { type: 'server' },
    iot1: { type: 'iot' },
    phone1: { type: 'ipphone' },
    sp1: { type: 'smartphone' },
  }

  const groups = groupDevicesByType(devices)
  assert.deepEqual(groups.all, ['r1', 'r2', 's1', 's2', 'ap1', 'pc1', 'lap1', 'ws1', 'tab1', 'srv1', 'iot1', 'phone1', 'sp1'])
  assert.deepEqual(groups.routers, ['r1', 'r2'])
  assert.deepEqual(groups.switches, ['s1', 's2', 'ap1'])
  assert.deepEqual(groups.hosts, ['pc1', 'lap1', 'ws1', 'tab1', 'srv1', 'iot1', 'phone1', 'sp1'])
  assert.deepEqual(groups.l3, ['r1', 'r2', 'pc1', 'lap1', 'ws1', 'tab1', 'srv1', 'iot1', 'phone1', 'sp1'])
  assert.deepEqual(groups.l2, ['s1', 's2', 'ap1'])
})

test('parsePingOutput extracts stats accurately', () => {
  const normalOutput = `PING pc2 (10.0.1.11) 56(84) bytes of data.
64 bytes from 10.0.1.11: icmp_seq=1 ttl=64 time=4.20 ms
64 bytes from 10.0.1.11: icmp_seq=2 ttl=64 time=4.35 ms

--- pc2 ping statistics ---
2 packets transmitted, 2 received, 0% packet loss, rtt avg 4.28 ms
`

  const stats = parsePingOutput(normalOutput)
  assert.equal(stats.transmitted, 2)
  assert.equal(stats.received, 2)
  assert.equal(stats.lossPct, 0)
  assert.equal(stats.rttAvgMs, 4.28)
  assert.equal(stats.ok, true)

  const lossOutput = `--- pc2 ping statistics ---
3 packets transmitted, 0 received, 100% packet loss
`
  const lossStats = parsePingOutput(lossOutput)
  assert.equal(lossStats.transmitted, 3)
  assert.equal(lossStats.received, 0)
  assert.equal(lossStats.lossPct, 100)
  assert.equal(lossStats.ok, false)
})

test('filterDeviceResults filters by name, type, and output', () => {
  const devices = ['r1', 'r2', 'pc1']
  const devicesMeta = {
    r1: { type: 'router' },
    r2: { type: 'router' },
    pc1: { type: 'host' },
  }
  const results = {
    r1: { output: '10.0.1.0/24 via 10.0.12.2', error: '', returncode: 0, elapsed_ms: 1.2, ok: true },
    r2: { output: '10.0.2.0/24 directly connected', error: '', returncode: 0, elapsed_ms: 0.9, ok: true },
    pc1: { output: 'pc1-eth1 10.0.1.10', error: '', returncode: 0, elapsed_ms: 0.5, ok: true },
  }

  // Search by name
  assert.deepEqual(filterDeviceResults(devices, results, devicesMeta, 'r1'), ['r1'])

  // Search by type
  assert.deepEqual(filterDeviceResults(devices, results, devicesMeta, 'router'), ['r1', 'r2'])

  // Search by output substring
  assert.deepEqual(filterDeviceResults(devices, results, devicesMeta, '10.0.12.2'), ['r1'])
  assert.deepEqual(filterDeviceResults(devices, results, devicesMeta, 'pc1-eth1'), ['pc1'])

  // Empty query
  assert.deepEqual(filterDeviceResults(devices, results, devicesMeta, ''), ['r1', 'r2', 'pc1'])
})

test('formatClusterReport produces structured markdown report', () => {
  const devices = ['r1', 'pc1']
  const devicesMeta = {
    r1: { type: 'router' },
    pc1: { type: 'host' },
  }
  const results = {
    r1: { output: 'r1-eth1 10.0.1.1/24', error: '', returncode: 0, elapsed_ms: 1.5, ok: true },
    pc1: { output: 'pc1-eth1 10.0.1.10/24', error: '', returncode: 0, elapsed_ms: 0.8, ok: true },
  }

  const report = formatClusterReport('show ip int brief', devices, results, devicesMeta)
  assert.match(report, /# NetLab Cluster CLI Natijalari/)
  assert.match(report, /Buyruq: `show ip int brief`/)
  assert.match(report, /## \[r1\] \(router\)/)
  assert.match(report, /r1-eth1 10.0.1.1\/24/)
  assert.match(report, /## \[pc1\] \(host\)/)
  assert.match(report, /pc1-eth1 10.0.1.10\/24/)
})
