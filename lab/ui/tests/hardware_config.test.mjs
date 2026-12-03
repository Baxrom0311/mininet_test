import assert from 'node:assert/strict'
import test from 'node:test'
import {
  getDefaultHardwareConfig,
  buildHardwareConfigPayload,
  mapCableFaultToTdrStatus,
  getSimulatedPhyRegisters,
  validateMacAddress,
  validateMtu,
  getDefaultMac,
  SPEED_OPTIONS,
  DUPLEX_OPTIONS,
  MTU_PRESETS,
  TRANSCEIVER_OPTIONS,
  QDISC_OPTIONS,
  CABLE_TYPE_OPTIONS,
  CABLE_FAULT_OPTIONS,
  LOOPBACK_OPTIONS,
  MDIX_OPTIONS,
  BER_OPTIONS,
} from '../.test-build/hardwareConfig.js'

test('Hardware Config Options & Presets: all required constants exist and match specs', () => {
  // Speed options
  const speeds = SPEED_OPTIONS.map((s) => s.value)
  assert.deepEqual(speeds, [
    '10 Mbps',
    '100 Mbps',
    '1 Gbps',
    '10 Gbps',
    '25 Gbps',
    '40 Gbps',
    '100 Gbps',
  ])

  // Duplex
  const duplexes = DUPLEX_OPTIONS.map((d) => d.value)
  assert.deepEqual(duplexes, ['full', 'half'])

  // MTU presets
  const mtus = MTU_PRESETS.map((m) => m.value)
  assert.ok(mtus.includes(1500))
  assert.ok(mtus.includes(9000))
  assert.ok(mtus.includes(1400))

  // Transceiver types
  const transceivers = TRANSCEIVER_OPTIONS.map((t) => t.value)
  assert.deepEqual(transceivers, [
    '1000BASE-T RJ45',
    '10GBASE-SR SFP+',
    '100BASE-TX',
    '10GBASE-T',
    '40GBASE-SR4',
  ])

  // Qdisc algorithms
  const qdiscs = QDISC_OPTIONS.map((q) => q.value)
  assert.deepEqual(qdiscs, ['fifo', 'fq_codel', 'prio'])

  // Cable types
  const cables = CABLE_TYPE_OPTIONS.map((c) => c.value)
  assert.deepEqual(cables, [
    'Cat5e UTP',
    'Cat6 UTP',
    'Cat6A STP',
    'Cat7',
    'Fiber OM3',
    'Fiber OS2',
  ])

  // Cable faults
  const faults = CABLE_FAULT_OPTIONS.map((f) => f.value)
  assert.deepEqual(faults, [
    'none',
    'open_pair_1_2',
    'short_pair_3_6',
    'attenuation',
    'cross_talk',
  ])

  // Loopback modes
  const loopbacks = LOOPBACK_OPTIONS.map((l) => l.value)
  assert.deepEqual(loopbacks, ['none', 'internal', 'remote'])

  // MDI/MDI-X modes
  const mdix = MDIX_OPTIONS.map((m) => m.value)
  assert.deepEqual(mdix, ['auto', 'mdi', 'mdix'])

  // BER simulation
  const bers = BER_OPTIONS.map((b) => b.value)
  assert.deepEqual(bers, ['< 1.0e-12', '1.0e-9', '1.0e-5'])
})

test('getDefaultHardwareConfig: initializes correct defaults for host, router, and switch', () => {
  // Host defaults
  const hostConfig = getDefaultHardwareConfig(1, 1, 'host')
  assert.equal(hostConfig.speed, '100 Mbps')
  assert.equal(hostConfig.duplex, 'full')
  assert.equal(hostConfig.mtu, 1500)
  assert.equal(hostConfig.mac, '00:00:00:00:01:01')
  assert.equal(hostConfig.transceiver, '1000BASE-T RJ45')
  assert.equal(hostConfig.autoneg, true)
  assert.equal(hostConfig.bw, 100)
  assert.equal(hostConfig.delay, '1ms')
  assert.equal(hostConfig.loss, 0)
  assert.equal(hostConfig.qdisc, 'fifo')
  assert.equal(hostConfig.cable_type, 'Cat6 UTP')
  assert.equal(hostConfig.cable_length_m, 15)
  assert.equal(hostConfig.cable_fault, 'none')
  assert.equal(hostConfig.loopback, 'none')
  assert.equal(hostConfig.eee, false)
  assert.equal(hostConfig.mdix, 'auto')
  assert.equal(hostConfig.ber, '< 1.0e-12')

  // Switch port 2
  const swConfig = getDefaultHardwareConfig(2, 2, 'switch')
  assert.equal(swConfig.mac, '00:00:00:00:01:02')

  // Tablet and IoT L3 MAC verification
  const tabConfig = getDefaultHardwareConfig(3, 1, 'tablet')
  assert.equal(tabConfig.mac, '00:00:00:00:03:01')
  const iotConfig = getDefaultHardwareConfig(4, 1, 'iot')
  assert.equal(iotConfig.mac, '00:00:00:00:04:01')

  // Custom link params override
  const customConfig = getDefaultHardwareConfig(1, 1, 'router', {
    bw: 1000,
    delay: '5ms',
    jitter: '2ms',
    loss: 1.5,
    queue: 500,
    qdisc: 'fq_codel',
  })
  assert.equal(customConfig.speed, '1 Gbps')
  assert.equal(customConfig.bw, 1000)
  assert.equal(customConfig.delay, '5ms')
  assert.equal(customConfig.jitter, '2ms')
  assert.equal(customConfig.loss, 1.5)
  assert.equal(customConfig.queue, 500)
  assert.equal(customConfig.qdisc, 'fq_codel')
})

test('MAC address and MTU validation helpers', () => {
  assert.equal(validateMacAddress('00:11:22:33:44:55'), true)
  assert.equal(validateMacAddress('aa:bb:cc:dd:ee:ff'), true)
  assert.equal(validateMacAddress('AA-BB-CC-DD-EE-FF'), true)
  assert.equal(validateMacAddress('invalid-mac'), false)
  assert.equal(validateMacAddress('00:11:22:33:44'), false)
  assert.equal(validateMacAddress('00:11:22:33:44:55:66'), false)
  assert.equal(validateMacAddress(''), false)

  assert.equal(validateMtu(1500), true)
  assert.equal(validateMtu(9000), true)
  assert.equal(validateMtu(68), true)
  assert.equal(validateMtu(9216), true)
  assert.equal(validateMtu(67), false)
  assert.equal(validateMtu(10000), false)
  assert.equal(validateMtu(NaN), false)
})

test('buildHardwareConfigPayload: sanitizes and formats complete payload', () => {
  const input = getDefaultHardwareConfig(1, 1, 'host')
  input.mac = ' 00:AA:BB:CC:DD:EE '
  input.loss = -5 // should clamp to 0
  input.bw = 0 // should clamp to min 1
  input.queue = 0 // should clamp to min 1
  input.cable_fault = 'attenuation'
  input.loopback = 'internal'
  input.eee = true

  const payload = buildHardwareConfigPayload(input)
  assert.equal(payload.mac, '00:aa:bb:cc:dd:ee')
  assert.equal(payload.loss, 0)
  assert.equal(payload.bw, 1)
  assert.equal(payload.queue, 1)
  assert.equal(payload.cable_fault, 'attenuation')
  assert.equal(payload.loopback, 'internal')
  assert.equal(payload.eee, true)
  assert.equal(payload.speed, '100 Mbps')
  assert.equal(payload.duplex, 'full')
  assert.equal(payload.qdisc, 'fifo')
})

test('mapCableFaultToTdrStatus: correctly computes TDR pinouts, impedance, and diagnostics', () => {
  // 1. None (Healthy cable)
  const norm = mapCableFaultToTdrStatus('none', 20, 'Cat6 UTP')
  assert.equal(norm.status, 'NORMAL')
  assert.equal(norm.operstate, 'UP')
  assert.equal(norm.healthy, true)
  assert.equal(norm.impedance_ohm, 100)
  assert.ok(norm.reflection_pct < 5)
  assert.equal(norm.pins.length, 8)
  for (const pin of norm.pins) {
    assert.equal(pin.state, 'OK')
  }

  // 2. Open circuit on pair 1-2
  const open = mapCableFaultToTdrStatus('open_pair_1_2', 50, 'Cat6 UTP')
  assert.equal(open.status, 'OPEN_PAIR')
  assert.equal(open.operstate, 'DOWN')
  assert.equal(open.healthy, false)
  assert.equal(open.impedance_ohm, 9999) // Infinite resistance
  assert.equal(open.reflection_pct, 100)
  assert.equal(open.fault_distance_m, 32.5) // ~65% of 50m
  const pin1 = open.pins.find((p) => p.pin === 1)
  const pin2 = open.pins.find((p) => p.pin === 2)
  const pin3 = open.pins.find((p) => p.pin === 3)
  assert.equal(pin1?.state, 'OPEN')
  assert.equal(pin2?.state, 'OPEN')
  assert.equal(pin3?.state, 'OK')

  // 3. Short circuit on pair 3-6
  const short = mapCableFaultToTdrStatus('short_pair_3_6', 100, 'Cat6 UTP')
  assert.equal(short.status, 'SHORT_CIRCUIT')
  assert.equal(short.operstate, 'DOWN')
  assert.equal(short.healthy, false)
  assert.equal(short.impedance_ohm, 0)
  assert.ok(short.reflection_pct > 90)
  const pin3Short = short.pins.find((p) => p.pin === 3)
  const pin6Short = short.pins.find((p) => p.pin === 6)
  const pin1Normal = short.pins.find((p) => p.pin === 1)
  assert.equal(pin3Short?.state, 'SHORT')
  assert.equal(pin6Short?.state, 'SHORT')
  assert.equal(pin1Normal?.state, 'OK')

  // 4. Attenuation
  const att = mapCableFaultToTdrStatus('attenuation', 15, 'Cat6 UTP')
  assert.equal(att.status, 'HIGH_ATTENUATION')
  assert.equal(att.operstate, 'DEGRADED')
  assert.equal(att.healthy, false)
  assert.ok(att.attenuation_db >= 35)
  for (const p of att.pins) {
    assert.equal(p.state, 'ATTENUATED')
  }

  // 5. Cross-talk
  const xtalk = mapCableFaultToTdrStatus('cross_talk', 15, 'Cat6 UTP')
  assert.equal(xtalk.status, 'CROSS_TALK')
  assert.equal(xtalk.operstate, 'DEGRADED')
  assert.equal(xtalk.healthy, false)
  for (const p of xtalk.pins) {
    assert.equal(p.state, 'NOISY')
  }
})

test('getSimulatedPhyRegisters: calculates accurate IEEE 802.3 register flags', () => {
  const cfg = getDefaultHardwareConfig(1, 1, 'host')
  cfg.autoneg = true
  cfg.duplex = 'full'
  cfg.loopback = 'none'

  const normRegs = getSimulatedPhyRegisters(cfg)
  assert.equal(normRegs.loopbackActive, false)
  assert.equal(normRegs.linkActive, true)
  assert.equal(normRegs.autoNegComplete, true)
  // BMCR has bit 12 (0x1000) for autoneg, bit 8 (0x0100) for duplex -> 0x1100
  assert.equal(normRegs.bmcrHex, '0x1100')

  // With internal loopback enabled
  cfg.loopback = 'internal'
  const lbRegs = getSimulatedPhyRegisters(cfg)
  assert.equal(lbRegs.loopbackActive, true)
  // Bit 14 (0x4000) added to BMCR
  assert.equal(lbRegs.bmcrHex, '0x5100')

  // With cable fault (open circuit), link goes down
  cfg.cable_fault = 'open_pair_1_2'
  const faultRegs = getSimulatedPhyRegisters(cfg)
  assert.equal(faultRegs.linkActive, false)
  assert.equal(faultRegs.autoNegComplete, false)
})
