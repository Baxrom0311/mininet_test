import assert from 'node:assert/strict'
import test from 'node:test'
import {
  calculateHostBits,
  prefixToNetmask,
  prefixToWildcard,
  calculateVlsmClient,
  generateCiscoConfig,
  generateCsv,
  suggestSubnetsFromProject,
} from '../.test-build/ipam.js'

test('VLSM helper: calculateHostBits, prefixToNetmask, and prefixToWildcard', () => {
  // calculateHostBits
  assert.equal(calculateHostBits(2), 2) // WAN: /30 (size 4, usable 2)
  assert.equal(calculateHostBits(1), 2) // Minimum 2 bits
  assert.equal(calculateHostBits(50), 6) // /26 (size 64, usable 62)
  assert.equal(calculateHostBits(120), 7) // /25 (size 128, usable 126)
  assert.equal(calculateHostBits(250), 8) // /24 (size 256, usable 254)

  // prefixToNetmask
  assert.equal(prefixToNetmask(24), '255.255.255.0')
  assert.equal(prefixToNetmask(25), '255.255.255.128')
  assert.equal(prefixToNetmask(26), '255.255.255.192')
  assert.equal(prefixToNetmask(30), '255.255.255.252')
  assert.equal(prefixToNetmask(16), '255.255.0.0')

  // prefixToWildcard
  assert.equal(prefixToWildcard(24), '0.0.0.255')
  assert.equal(prefixToWildcard(25), '0.0.0.127')
  assert.equal(prefixToWildcard(26), '0.0.0.63')
  assert.equal(prefixToWildcard(30), '0.0.0.3')
})

test('calculateVlsmClient: optimal descending allocation for campus requirements', () => {
  const root = '10.0.0.0/16'
  const requirements = [
    { id: '1', name: 'WAN_Link', hosts: 2, color: '#f59e0b' },
    { id: '2', name: 'IT_Dept', hosts: 120, color: '#3b82f6' },
    { id: '3', name: 'HR_Staff', hosts: 50, color: '#10b981' },
  ]

  const plan = calculateVlsmClient(root, requirements)

  assert.equal(plan.root_cidr, '10.0.0.0/16')
  assert.equal(plan.total_addresses, 65536)
  assert.equal(plan.subnets.length, 3)

  // Must be sorted descending by required hosts: IT (120) -> HR (50) -> WAN (2)
  const [itSub, hrSub, wanSub] = plan.subnets

  assert.equal(itSub.name, 'IT_Dept')
  assert.equal(itSub.cidr, '10.0.0.0/25')
  assert.equal(itSub.network_address, '10.0.0.0')
  assert.equal(itSub.netmask, '255.255.255.128')
  assert.equal(itSub.first_usable, '10.0.0.1')
  assert.equal(itSub.last_usable, '10.0.0.126')
  assert.equal(itSub.broadcast_address, '10.0.0.127')
  assert.equal(itSub.usable_hosts, 126)
  assert.equal(itSub.waste_hosts, 6)
  assert.equal(itSub.gateway, '10.0.0.1')

  assert.equal(hrSub.name, 'HR_Staff')
  assert.equal(hrSub.cidr, '10.0.0.128/26')
  assert.equal(hrSub.network_address, '10.0.0.128')
  assert.equal(hrSub.netmask, '255.255.255.192')
  assert.equal(hrSub.first_usable, '10.0.0.129')
  assert.equal(hrSub.last_usable, '10.0.0.190')
  assert.equal(hrSub.broadcast_address, '10.0.0.191')
  assert.equal(hrSub.usable_hosts, 62)
  assert.equal(hrSub.waste_hosts, 12)

  assert.equal(wanSub.name, 'WAN_Link')
  assert.equal(wanSub.cidr, '10.0.0.192/30')
  assert.equal(wanSub.network_address, '10.0.0.192')
  assert.equal(wanSub.netmask, '255.255.255.252')
  assert.equal(wanSub.first_usable, '10.0.0.193')
  assert.equal(wanSub.last_usable, '10.0.0.194')
  assert.equal(wanSub.broadcast_address, '10.0.0.195')
  assert.equal(wanSub.usable_hosts, 2)
  assert.equal(wanSub.waste_hosts, 0)
  assert.equal(wanSub.utilization_pct, 100)

  // Overall metrics
  assert.equal(plan.allocated_addresses, 128 + 64 + 4)
  assert.equal(plan.free_addresses, 65536 - (128 + 64 + 4))
  assert.ok(plan.free_blocks.length > 0)
})

test('calculateVlsmClient: capacity overflow throws informative error', () => {
  const root = '192.168.1.0/24'
  const requirements = [
    { id: '1', name: 'Sub1', hosts: 150 },
    { id: '2', name: 'Sub2', hosts: 150 },
  ]

  assert.throws(() => {
    calculateVlsmClient(root, requirements)
  }, /sig'imi yetarli emas/i)
})

test('generateCiscoConfig: generates valid Cisco IOS CLI configuration', () => {
  const subnets = [
    {
      name: 'LAN_Office',
      requested_hosts: 50,
      allocated_size: 64,
      usable_hosts: 62,
      waste_hosts: 12,
      utilization_pct: 80.65,
      efficiency_pct: 78.13,
      cidr: '10.0.0.0/26',
      network_address: '10.0.0.0',
      prefix_len: 26,
      netmask: '255.255.255.192',
      wildcard: '0.0.0.63',
      broadcast_address: '10.0.0.63',
      first_usable: '10.0.0.1',
      last_usable: '10.0.0.62',
      usable_range: { first: '10.0.0.1', last: '10.0.0.62' },
      gateway: '10.0.0.1',
      device: 'r1',
      interface: 'r1-eth1',
      vlan: 10,
      description: 'Office network',
      color: '#3b82f6',
    },
  ]

  const cli = generateCiscoConfig(subnets)
  assert.ok(cli.includes('configure terminal'))
  assert.ok(cli.includes('interface GigabitEthernet0/1.10'))
  assert.ok(cli.includes('encapsulation dot1Q 10'))
  assert.ok(cli.includes('ip address 10.0.0.1 255.255.255.192'))
  assert.ok(cli.includes('no shutdown'))
  assert.ok(cli.includes('write memory'))
})

test('generateCsv: generates standard CSV rows', () => {
  const subnets = [
    {
      name: 'IT_Ops',
      requested_hosts: 120,
      allocated_size: 128,
      usable_hosts: 126,
      waste_hosts: 6,
      utilization_pct: 95.24,
      efficiency_pct: 93.75,
      cidr: '192.168.1.0/25',
      network_address: '192.168.1.0',
      prefix_len: 25,
      netmask: '255.255.255.128',
      wildcard: '0.0.0.127',
      broadcast_address: '192.168.1.127',
      first_usable: '192.168.1.1',
      last_usable: '192.168.1.126',
      usable_range: { first: '192.168.1.1', last: '192.168.1.126' },
      gateway: '192.168.1.1',
      device: 'r1',
      interface: 'r1-eth1',
      description: '',
      color: '#3b82f6',
    },
  ]

  const csv = generateCsv(subnets)
  const lines = csv.trim().split('\n')
  assert.equal(lines.length, 2)
  assert.ok(lines[0].startsWith('Subnet Name,Requested Hosts,Allocated Size'))
  assert.ok(lines[1].includes('IT_Ops,120,128,126,/25,192.168.1.0/25'))
})

test('suggestSubnetsFromProject: detects WAN and LAN links from topology', () => {
  const project = {
    version: 1,
    name: 'test_top',
    devices: {
      r1: { id: 1, type: 'router' },
      r2: { id: 2, type: 'router' },
      pc1: { id: 3, type: 'host' },
    },
    links: {
      l1: { a: { dev: 'r1', port: 1 }, b: { dev: 'r2', port: 1 } },
      l2: { a: { dev: 'r1', port: 2 }, b: { dev: 'pc1', port: 1 } },
    },
    p4_programs: {},
    controllers: {},
    scenarios: {},
    notes: '',
  }

  const suggestions = suggestSubnetsFromProject(project)
  assert.ok(suggestions.some((s) => s.hosts === 2 && s.name.startsWith('WAN_')))
  assert.ok(suggestions.some((s) => s.hosts >= 14 && s.name.startsWith('LAN_')))
})

test('suggestSubnetsFromProject: detects LAN links for laptop, workstation, ipphone, smartphone, tablet, iot', () => {
  const project = {
    version: 1,
    name: 'test_endpoints_ipam',
    devices: {
      r1: { id: 1, type: 'router' },
      lap1: { id: 2, type: 'laptop' },
      ws1: { id: 3, type: 'workstation' },
      phone1: { id: 4, type: 'ipphone' },
      sp1: { id: 5, type: 'smartphone' },
      tab1: { id: 6, type: 'tablet' },
      iot1: { id: 7, type: 'iot' },
    },
    links: {
      l1: { a: { dev: 'r1', port: 1 }, b: { dev: 'lap1', port: 1 } },
      l2: { a: { dev: 'r1', port: 2 }, b: { dev: 'ws1', port: 1 } },
      l3: { a: { dev: 'r1', port: 3 }, b: { dev: 'phone1', port: 1 } },
      l4: { a: { dev: 'r1', port: 4 }, b: { dev: 'sp1', port: 1 } },
      l5: { a: { dev: 'r1', port: 5 }, b: { dev: 'tab1', port: 1 } },
      l6: { a: { dev: 'r1', port: 6 }, b: { dev: 'iot1', port: 1 } },
    },
  }

  const suggestions = suggestSubnetsFromProject(project)
  assert.equal(suggestions.length, 6)
  assert.ok(suggestions.every((s) => s.hosts === 14 && s.name.startsWith('LAN_')))
})
