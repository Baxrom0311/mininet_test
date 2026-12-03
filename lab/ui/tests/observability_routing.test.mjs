import assert from 'node:assert/strict'
import test from 'node:test'
import {
  parseWiresharkFilter,
  parseIncomingPacket,
} from '../.test-build/packetFilter.js'
import {
  ipToInt,
  intToIp,
  intToBinary,
  parseCidr,
  matchesSubnet,
  evaluateLpm,
} from '../.test-build/routingLpm.js'

test('LivePacketDrawer Wireshark filter: protocol shortcuts and expressions', () => {
  const dummyPkt = {
    no: 1,
    id: 'p1',
    ts: 100,
    relTime: '+0.10s',
    timeStr: '12:00:00',
    link: 'l1',
    dir: 'ab',
    proto: 'TCP',
    src: '10.0.1.10:45678',
    dst: '10.0.2.20:80',
    srcIp: '10.0.1.10',
    dstIp: '10.0.2.20',
    srcPort: 45678,
    dstPort: 80,
    size: 74,
    summary: '10.0.1.10.45678 > 10.0.2.20.80: Flags [S], seq 1000',
    dropped: false,
    raw: {},
  }

  // 1. Bo'sh filtr
  assert.equal(parseWiresharkFilter('').matcher(dummyPkt), true)

  // 2. Protokol shortcut (tcp, udp, icmp)
  assert.equal(parseWiresharkFilter('tcp').matcher(dummyPkt), true)
  assert.equal(parseWiresharkFilter('udp').matcher(dummyPkt), false)
  assert.equal(parseWiresharkFilter('!udp').matcher(dummyPkt), true)

  // 3. ip.addr == X
  assert.equal(parseWiresharkFilter('ip.addr == 10.0.1.10').matcher(dummyPkt), true)
  assert.equal(parseWiresharkFilter('ip.addr == 10.0.2.20').matcher(dummyPkt), true)
  assert.equal(parseWiresharkFilter('ip.addr == 192.168.1.1').matcher(dummyPkt), false)

  // 4. ip.src va ip.dst
  assert.equal(parseWiresharkFilter('ip.src == 10.0.1.10').matcher(dummyPkt), true)
  assert.equal(parseWiresharkFilter('ip.src == 10.0.2.20').matcher(dummyPkt), false)
  assert.equal(parseWiresharkFilter('ip.dst == 10.0.2.20').matcher(dummyPkt), true)

  // 5. Portlar: port == 80
  assert.equal(parseWiresharkFilter('port == 80').matcher(dummyPkt), true)
  assert.equal(parseWiresharkFilter('port == 53').matcher(dummyPkt), false)

  // 6. Paket hajmi: len > 60
  assert.equal(parseWiresharkFilter('len > 60').matcher(dummyPkt), true)
  assert.equal(parseWiresharkFilter('len < 50').matcher(dummyPkt), false)

  // 7. Mantiqiy birikmalar: "tcp and port == 80"
  assert.equal(parseWiresharkFilter('tcp and port == 80').matcher(dummyPkt), true)
  assert.equal(parseWiresharkFilter('tcp and port == 443').matcher(dummyPkt), false)
  assert.equal(parseWiresharkFilter('udp or port == 80').matcher(dummyPkt), true)

  // 8. Dropped paketlar
  const dropPkt = { ...dummyPkt, dropped: true }
  assert.equal(parseWiresharkFilter('drop').matcher(dropPkt), true)
  assert.equal(parseWiresharkFilter('drop').matcher(dummyPkt), false)
})

test('LivePacketDrawer parseIncomingPacket: raw tcpdump summary extraction', () => {
  const links = {
    l1: { a: { dev: 'r1', port: 1 }, b: { dev: 'r2', port: 1 } },
  }

  const rawPkt = {
    ts: 1700000000.5,
    link: 'l1',
    dir: 'ab',
    proto: 'TCP',
    summary: 'IP 10.0.1.10.45678 > 10.0.2.20.80: Flags [S], seq 100, length 0',
  }

  const parsed = parseIncomingPacket(rawPkt, 1, 1700000000, links)
  assert.equal(parsed.no, 1)
  assert.equal(parsed.srcIp, '10.0.1.10')
  assert.equal(parsed.dstIp, '10.0.2.20')
  assert.equal(parsed.srcPort, 45678)
  assert.equal(parsed.dstPort, 80)
  assert.equal(parsed.proto, 'TCP')
  assert.equal(parsed.dropped, false)
})

test('RoutingTableExplorer IPv4 conversion: ipToInt, intToIp and intToBinary', () => {
  assert.equal(ipToInt('0.0.0.0'), 0)
  assert.equal(ipToInt('255.255.255.255'), 0xffffffff >>> 0)
  assert.equal(ipToInt('10.0.1.1'), ((10 << 24) | (0 << 16) | (1 << 8) | 1) >>> 0)

  assert.equal(intToIp(0), '0.0.0.0')
  assert.equal(intToIp(0xffffffff >>> 0), '255.255.255.255')
  assert.equal(intToIp(ipToInt('192.168.1.100')), '192.168.1.100')

  const bin = intToBinary(ipToInt('10.0.1.1'))
  assert.equal(bin, '00001010.00000000.00000001.00000001')
})

test('RoutingTableExplorer CIDR parsing and subnet matching', () => {
  const c0 = parseCidr('0.0.0.0/0')
  assert.equal(c0.prefixLen, 0)
  assert.equal(c0.maskInt, 0)

  const c24 = parseCidr('10.0.1.0/24')
  assert.equal(c24.prefixLen, 24)
  assert.equal(c24.netIp, '10.0.1.0')

  const ipMatch = ipToInt('10.0.1.45')
  const ipOther = ipToInt('10.0.2.45')

  assert.equal(matchesSubnet(ipMatch, c24.netInt, c24.maskInt), true)
  assert.equal(matchesSubnet(ipOther, c24.netInt, c24.maskInt), false)
  assert.equal(matchesSubnet(ipOther, c0.netInt, c0.maskInt), true) // Default route matches all
})

test('RoutingTableExplorer evaluateLpm: Longest Prefix Match and AD tie-breaking', () => {
  const routes = [
    {
      id: 'r_default',
      prefix: '0.0.0.0/0',
      protocol: 'S',
      protocolName: 'Static',
      ad: 1,
      metric: 0,
      nexthop: '10.0.0.1',
      iface: 'eth0',
      active: true,
      prefixLen: 0,
      netInt: parseCidr('0.0.0.0/0').netInt,
      maskInt: parseCidr('0.0.0.0/0').maskInt,
    },
    {
      id: 'r_supernet',
      prefix: '10.0.0.0/16',
      protocol: 'O',
      protocolName: 'OSPF',
      ad: 110,
      metric: 20,
      nexthop: '10.0.12.2',
      iface: 'eth1',
      active: true,
      prefixLen: 16,
      netInt: parseCidr('10.0.0.0/16').netInt,
      maskInt: parseCidr('10.0.0.0/16').maskInt,
    },
    {
      id: 'r_specific',
      prefix: '10.0.1.0/24',
      protocol: 'C',
      protocolName: 'Connected',
      ad: 0,
      metric: 0,
      nexthop: 'Directly Connected',
      iface: 'r1-eth1',
      active: true,
      prefixLen: 24,
      netInt: parseCidr('10.0.1.0/24').netInt,
      maskInt: parseCidr('10.0.1.0/24').maskInt,
    },
  ]

  // Test 1: 10.0.1.45 manziliga 3 ta marshrut mos keladi (/24, /16, /0).
  // Longest Prefix Match qoidasiga ko'ra /24 g'olib chiqishi kerak!
  const res1 = evaluateLpm('10.0.1.45', routes)
  assert.equal(res1.valid, true)
  assert.equal(res1.candidates.length, 3)
  assert.equal(res1.winner?.prefix, '10.0.1.0/24')
  assert.equal(res1.winner?.prefixLen, 24)
  assert.equal(res1.action, 'DIRECT') // Connected route

  // Test 2: 10.0.2.100 manziliga /24 mos kelmaydi, faqat /16 va /0 mos keladi.
  // /16 g'olib bo'lishi kerak!
  const res2 = evaluateLpm('10.0.2.100', routes)
  assert.equal(res2.candidates.length, 2)
  assert.equal(res2.winner?.prefix, '10.0.0.0/16')
  assert.equal(res2.action, 'FORWARD')
  assert.equal(res2.nextHop, '10.0.12.2')

  // Test 3: 8.8.8.8 manziliga faqat default route (0.0.0.0/0) mos keladi.
  const res3 = evaluateLpm('8.8.8.8', routes)
  assert.equal(res3.candidates.length, 1)
  assert.equal(res3.winner?.prefix, '0.0.0.0/0')

  // Test 4: Default route yo'q bo'lsa va IP topilmasa -> DROP
  const noDefaultRoutes = routes.filter((r) => r.prefix !== '0.0.0.0/0')
  const res4 = evaluateLpm('192.168.1.1', noDefaultRoutes)
  assert.equal(res4.winner, null)
  assert.equal(res4.action, 'DROP')

  // Test 5: Teng prefiks uzunligi bo'lganda AD solishtirish:
  // Masalan, /24 OSPF (AD 110) vs /24 Static (AD 1). Static yutishi kerak!
  const tieRoutes = [
    {
      id: 'r_ospf',
      prefix: '172.16.1.0/24',
      protocol: 'O',
      protocolName: 'OSPF',
      ad: 110,
      metric: 20,
      nexthop: '10.0.12.2',
      iface: 'eth1',
      active: true,
      prefixLen: 24,
      netInt: parseCidr('172.16.1.0/24').netInt,
      maskInt: parseCidr('172.16.1.0/24').maskInt,
    },
    {
      id: 'r_static',
      prefix: '172.16.1.0/24',
      protocol: 'S',
      protocolName: 'Static',
      ad: 1,
      metric: 0,
      nexthop: '10.0.12.3',
      iface: 'eth2',
      active: true,
      prefixLen: 24,
      netInt: parseCidr('172.16.1.0/24').netInt,
      maskInt: parseCidr('172.16.1.0/24').maskInt,
    },
  ]
  const tieRes = evaluateLpm('172.16.1.50', tieRoutes)
  assert.equal(tieRes.winner?.protocol, 'S')
  assert.equal(tieRes.winner?.ad, 1)
})
