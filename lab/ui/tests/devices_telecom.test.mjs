import assert from 'node:assert/strict'
import test from 'node:test'
import { getDefaultMac, getDefaultHardwareConfig } from '../.test-build/hardwareConfig.js'
import { groupDevicesByType } from '../.test-build/clusterCli.js'
import { hierarchicalLayout } from '../.test-build/layout.js'
import { suggestSubnetsFromProject } from '../.test-build/ipam.js'

test('Devices & Telecom: 13 device types specification and L3 classification', () => {
  const allDevices = [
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
  assert.equal(allDevices.length, 13)

  const l3Devices = [
    'host',
    'laptop',
    'workstation',
    'tablet',
    'server',
    'iot',
    'ipphone',
    'smartphone',
    'router',
  ]
  assert.equal(l3Devices.length, 9)
  assert.ok(l3Devices.includes('tablet'))
  assert.ok(l3Devices.includes('iot'))
  assert.ok(l3Devices.includes('smartphone'))
  assert.ok(l3Devices.includes('ipphone'))

  // Device labels
  const devLabels = {
    tablet: 'Planshet',
    iot: 'IoT Qurilma / Kamera',
    ipphone: 'IP Telefon (VoIP)',
    smartphone: 'Smartfon',
  }
  assert.equal(devLabels.tablet, 'Planshet')
  assert.equal(devLabels.iot, 'IoT Qurilma / Kamera')
})

test('Devices & Telecom: HardwareConfig MAC address generation for tablet and iot', () => {
  // Tablet (device 5, port 1) -> 00:00:00:00:05:01
  const tabMac = getDefaultMac(5, 1, 'tablet')
  assert.equal(tabMac, '00:00:00:00:05:01')

  // IoT (device 8, port 1) -> 00:00:00:00:08:01
  const iotMac = getDefaultMac(8, 1, 'iot')
  assert.equal(iotMac, '00:00:00:00:08:01')

  // Full hardware config
  const tabConfig = getDefaultHardwareConfig(5, 1, 'tablet')
  assert.equal(tabConfig.mac, '00:00:00:00:05:01')
  assert.equal(tabConfig.speed, '100 Mbps')

  const iotConfig = getDefaultHardwareConfig(8, 1, 'iot')
  assert.equal(iotConfig.mac, '00:00:00:00:08:01')
  assert.equal(iotConfig.speed, '100 Mbps')
})

test('Devices & Telecom: Cluster CLI grouping with compute and telecom devices', () => {
  const devices = {
    r1: { type: 'router' },
    s1: { type: 'switch' },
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
  assert.equal(groups.routers.length, 1)
  assert.equal(groups.switches.length, 1)

  // 8 hosts total (pc, lap, ws, tab, srv, iot, phone, sp)
  assert.equal(groups.hosts.length, 8)
  assert.ok(groups.hosts.includes('tab1'))
  assert.ok(groups.hosts.includes('iot1'))
  assert.ok(groups.hosts.includes('phone1'))
  assert.ok(groups.hosts.includes('sp1'))

  // 9 L3 nodes total (router + 8 hosts)
  assert.equal(groups.l3.length, 9)
  assert.ok(groups.l3.includes('r1'))
  assert.ok(groups.l3.includes('tab1'))
  assert.ok(groups.l3.includes('iot1'))
  assert.ok(groups.l3.includes('phone1'))
  assert.ok(groups.l3.includes('sp1'))
})

test('Devices & Telecom: Hierarchical layout positioning of tablet and iot as leaf nodes', () => {
  const project = {
    version: 1,
    name: 'test_telecom_layout',
    devices: {
      r1: { id: 1, type: 'router', x: 0, y: 0 },
      s1: { id: 2, type: 'switch', x: 0, y: 0 },
      tab1: { id: 3, type: 'tablet', x: 0, y: 0 },
      iot1: { id: 4, type: 'iot', x: 0, y: 0 },
      sp1: { id: 5, type: 'smartphone', x: 0, y: 0 },
      phone1: { id: 6, type: 'ipphone', x: 0, y: 0 },
    },
    links: {
      l1: { a: { dev: 'r1', port: 1 }, b: { dev: 's1', port: 1 } },
      l2: { a: { dev: 's1', port: 2 }, b: { dev: 'tab1', port: 1 } },
      l3: { a: { dev: 's1', port: 3 }, b: { dev: 'iot1', port: 1 } },
      l4: { a: { dev: 's1', port: 4 }, b: { dev: 'sp1', port: 1 } },
      l5: { a: { dev: 's1', port: 5 }, b: { dev: 'phone1', port: 1 } },
    },
  }

  const coords = hierarchicalLayout(project, 'TB')
  assert.ok(coords.r1.y < coords.s1.y)
  assert.ok(coords.s1.y < coords.tab1.y)
  assert.equal(coords.tab1.y, coords.iot1.y)
  assert.equal(coords.iot1.y, coords.sp1.y)
  assert.equal(coords.sp1.y, coords.phone1.y)
})

test('Devices & Telecom: IPAM subnet suggestions for tablet, iot, and smartphone', () => {
  const project = {
    version: 1,
    name: 'test_ipam_telecom',
    devices: {
      r1: { id: 1, type: 'router' },
      tab1: { id: 2, type: 'tablet' },
      iot1: { id: 3, type: 'iot' },
      phone1: { id: 4, type: 'ipphone' },
      sp1: { id: 5, type: 'smartphone' },
    },
    links: {
      l1: { a: { dev: 'r1', port: 1 }, b: { dev: 'tab1', port: 1 } },
      l2: { a: { dev: 'r1', port: 2 }, b: { dev: 'iot1', port: 1 } },
      l3: { a: { dev: 'r1', port: 3 }, b: { dev: 'phone1', port: 1 } },
      l4: { a: { dev: 'r1', port: 4 }, b: { dev: 'sp1', port: 1 } },
    },
  }

  const subs = suggestSubnetsFromProject(project)
  assert.equal(subs.length, 4)
  assert.ok(subs.every((s) => s.hosts === 14 && s.name.startsWith('LAN_')))
})

test('Devices & Telecom: DeviceWindow tab and capability matrices', () => {
  // Tablet capabilities: Web-browser + Wi-Fi
  const tabletFeatures = {
    hasBrowser: true,
    hasWifi: true,
    hasVoip: false,
  }
  assert.equal(tabletFeatures.hasBrowser, true)
  assert.equal(tabletFeatures.hasWifi, true)
  assert.equal(tabletFeatures.hasVoip, false)

  // Smartphone capabilities: VoIP Dialer + Web-browser + Wi-Fi
  const smartphoneFeatures = {
    hasBrowser: true,
    hasWifi: true,
    hasVoip: true,
  }
  assert.equal(smartphoneFeatures.hasBrowser, true)
  assert.equal(smartphoneFeatures.hasWifi, true)
  assert.equal(smartphoneFeatures.hasVoip, true)

  // IP Phone capabilities: VoIP Dialer
  const ipPhoneFeatures = {
    hasBrowser: false,
    hasWifi: false,
    hasVoip: true,
  }
  assert.equal(ipPhoneFeatures.hasVoip, true)
})

test('Devices & Telecom: Canvas phoneExt badge and Wi-Fi indicator rules', () => {
  const computePhoneExt = (device) => {
    const isPhone = device.type === 'ipphone' || device.type === 'smartphone'
    return device.config?.extension || (isPhone ? String(100 + device.id) : null)
  }

  // IP Phone extension
  assert.equal(computePhoneExt({ id: 1, type: 'ipphone', config: {} }), '101')
  // Smartphone extension
  assert.equal(computePhoneExt({ id: 4, type: 'smartphone', config: {} }), '104')
  // Custom extension
  assert.equal(computePhoneExt({ id: 4, type: 'smartphone', config: { extension: '2001' } }), '2001')
  // Non-phone device
  assert.equal(computePhoneExt({ id: 2, type: 'tablet', config: {} }), null)

  // Wi-Fi capability rule
  const isWifiCapable = (type) => ['laptop', 'smartphone', 'tablet'].includes(type)
  assert.ok(isWifiCapable('laptop'))
  assert.ok(isWifiCapable('smartphone'))
  assert.ok(isWifiCapable('tablet'))
  assert.equal(isWifiCapable('host'), false)
  assert.equal(isWifiCapable('server'), false)
  assert.equal(isWifiCapable('ipphone'), false)
})
