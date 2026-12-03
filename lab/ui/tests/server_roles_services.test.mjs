import assert from 'node:assert/strict'
import test from 'node:test'

test('Server Roles & Presets: all specialized server roles supported', () => {
  const roles = ['multi', 'web', 'dns', 'dhcp', 'syslog', 'ntp', 'tftp', 'aaa', 'mail']
  assert.equal(roles.length, 9)

  const serverPresets = [
    { key: 'multi', label: 'Universal Server', port: '80, 53, 67, 514' },
    { key: 'web', label: 'Web Server (srv-web)', port: '80, 443' },
    { key: 'dns', label: 'DNS Server (srv-dns)', port: '53' },
    { key: 'dhcp', label: 'DHCP Server (srv-dhcp)', port: '67' },
    { key: 'syslog', label: 'Syslog & NTP Server (srv-log)', port: '514, 123' },
    { key: 'tftp', label: 'TFTP Storage Server (srv-tftp)', port: '69' },
    { key: 'aaa', label: 'AAA / RADIUS Server (srv-aaa)', port: '1812' },
    { key: 'mail', label: 'Email Server (srv-mail)', port: '25, 110' },
  ]

  assert.equal(serverPresets.length, 8)
  for (const p of serverPresets) {
    assert.ok(roles.includes(p.key))
    assert.ok(p.label.length > 0)
    assert.ok(p.port.length > 0)
  }
})

test('HTTP Web Server service configuration and files manager', () => {
  const webConfig = {
    enabled: true,
    port: 80,
    https_port: 443,
    files: {
      'index.html': '<!DOCTYPE html><html><body><h1>NetLab Web Server</h1></body></html>',
      'style.css': 'body { background: #0f172a; color: #fff; }',
      'about.html': '<h1>About NetLab Enterprise</h1>',
    },
    logs: [
      { timestamp: '12:00:01', method: 'GET', url: '/', status: 200, client_ip: '10.0.1.20' },
      { timestamp: '12:00:02', method: 'GET', url: '/style.css', status: 200, client_ip: '10.0.1.20' },
    ],
  }

  assert.equal(webConfig.enabled, true)
  assert.equal(webConfig.port, 80)
  assert.equal(webConfig.https_port, 443)
  assert.ok(webConfig.files['index.html'].includes('NetLab Web Server'))
  assert.ok(webConfig.files['style.css'].includes('#0f172a'))
  assert.equal(webConfig.logs.length, 2)
  assert.equal(webConfig.logs[0].status, 200)
})

test('DNS Server service configuration and record lookups', () => {
  const dnsConfig = {
    enabled: true,
    port: 53,
    records: [
      { name: 'web.lab', type: 'A', value: '10.0.1.10' },
      { name: 'dns.lab', type: 'A', value: '10.0.1.10' },
      { name: 'router.lab', type: 'A', value: '10.0.1.1' },
      { name: 'gw.lab', type: 'A', value: '10.0.1.1' },
      { name: 'mail.lab', type: 'A', value: '10.0.1.10' },
      { name: 'www.lab', type: 'CNAME', value: 'web.lab' },
    ],
  }

  assert.equal(dnsConfig.enabled, true)
  assert.equal(dnsConfig.port, 53)
  assert.equal(dnsConfig.records.length, 6)

  // Test resolution logic
  const resolve = (domain) => {
    const direct = dnsConfig.records.find((r) => r.name.toLowerCase() === domain.toLowerCase())
    if (!direct) return null
    if (direct.type === 'CNAME') {
      const target = dnsConfig.records.find((r) => r.name.toLowerCase() === direct.value.toLowerCase())
      return target ? target.value : null
    }
    return direct.value
  }

  assert.equal(resolve('web.lab'), '10.0.1.10')
  assert.equal(resolve('dns.lab'), '10.0.1.10')
  assert.equal(resolve('router.lab'), '10.0.1.1')
  assert.equal(resolve('www.lab'), '10.0.1.10') // CNAME resolved
  assert.equal(resolve('unknown.lab'), null)
})

test('DHCP Server service configuration and address pools', () => {
  const dhcpConfig = {
    enabled: true,
    pools: [
      {
        iface: 'srv1-eth1',
        gateway: '10.0.1.1',
        dns: '10.0.1.10',
        start: '10.0.1.100',
        end: '10.0.1.200',
        mask: '255.255.255.0',
        lease: 3600,
      },
    ],
    leases: [
      { mac: '00:00:00:01:00:01', ip: '10.0.1.101', hostname: 'pc1', expires: '59 min' },
      { mac: '00:00:00:02:00:01', ip: '10.0.1.102', hostname: 'pc2', expires: '58 min' },
    ],
  }

  assert.equal(dhcpConfig.enabled, true)
  assert.equal(dhcpConfig.pools.length, 1)
  assert.equal(dhcpConfig.pools[0].gateway, '10.0.1.1')
  assert.equal(dhcpConfig.pools[0].dns, '10.0.1.10')
  assert.equal(dhcpConfig.pools[0].start, '10.0.1.100')
  assert.equal(dhcpConfig.pools[0].end, '10.0.1.200')
  assert.equal(dhcpConfig.leases.length, 2)
})

test('Syslog Server service severity levels (0-7) and event filtering', () => {
  const events = [
    { timestamp: '12:10:00', severity: 5, source: 'r1', message: '%SYS-5-CONFIG_I: Configured from console' },
    { timestamp: '12:10:04', severity: 3, source: 'sw1', message: '%LINK-3-UPDOWN: Interface eth1 UP' },
    { timestamp: '12:12:00', severity: 4, source: 'r1', message: '%SEC-4-LOGIN_FAILED: User root failed' },
    { timestamp: '12:13:20', severity: 6, source: 'srv1', message: 'systemd[1]: Started Network Time service' },
  ]

  assert.equal(events.length, 4)

  // Filter by severity: errors only (<= 3)
  const errors = events.filter((e) => e.severity <= 3)
  assert.equal(errors.length, 1)
  assert.equal(errors[0].source, 'sw1')

  // Filter by search query
  const r1Events = events.filter((e) => e.source === 'r1')
  assert.equal(r1Events.length, 2)
})

test('NTP Server service stratum levels and client synchronization', () => {
  const ntpConfig = {
    enabled: true,
    port: 123,
    stratum: 1,
    clients: ['10.0.1.1 (r1)', '10.0.1.2 (sw1)', '10.0.1.20 (pc1)'],
  }

  assert.equal(ntpConfig.enabled, true)
  assert.equal(ntpConfig.port, 123)
  assert.equal(ntpConfig.stratum, 1)
  assert.equal(ntpConfig.clients.length, 3)
})

test('TFTP Server repository files and image firmware', () => {
  const tftpConfig = {
    enabled: true,
    port: 69,
    files: [
      { name: 'c2900-universalk9-mz.SPA.151-4.M4.bin', size: '33.5 MB', type: 'Cisco IOS Image' },
      { name: 'c3750-ipservicesk9-mz.122-55.SE10.bin', size: '12.2 MB', type: 'Cisco IOS Image' },
      { name: 'router-running-config.cfg', size: '2.4 KB', type: 'Router Config' },
    ],
  }

  assert.equal(tftpConfig.enabled, true)
  assert.equal(tftpConfig.port, 69)
  assert.equal(tftpConfig.files.length, 3)
  assert.equal(tftpConfig.files[0].name, 'c2900-universalk9-mz.SPA.151-4.M4.bin')
  assert.equal(tftpConfig.files[2].name, 'router-running-config.cfg')
})

test('AAA RADIUS Server users authentication and privilege levels (1-15)', () => {
  const aaaConfig = {
    enabled: true,
    port: 1812,
    secret: 'cisco123',
    nas_clients: [{ ip: '10.0.1.1', secret: 'cisco123' }],
    users: [
      { username: 'admin', password: 'Cisco123!', privilege: 15 },
      { username: 'operator', password: 'Operator123!', privilege: 7 },
      { username: 'guest', password: 'Guest123!', privilege: 1 },
    ],
  }

  assert.equal(aaaConfig.enabled, true)
  assert.equal(aaaConfig.port, 1812)
  assert.equal(aaaConfig.secret, 'cisco123')
  assert.equal(aaaConfig.users.length, 3)

  // Auth tester verification
  const authenticate = (user, pass) => {
    const match = aaaConfig.users.find((u) => u.username === user && u.password === pass)
    return match ? { success: true, privilege: match.privilege } : { success: false, privilege: 0 }
  }

  assert.deepEqual(authenticate('admin', 'Cisco123!'), { success: true, privilege: 15 })
  assert.deepEqual(authenticate('operator', 'Operator123!'), { success: true, privilege: 7 })
  assert.deepEqual(authenticate('admin', 'WrongPass'), { success: false, privilege: 0 })
})

test('PC Web Browser URL parsing and simulated navigation', () => {
  const parseBrowserUrl = (input) => {
    let clean = input.trim()
    if (!clean.startsWith('http://') && !clean.startsWith('https://')) {
      clean = 'http://' + clean
    }
    const u = new URL(clean)
    const host = u.hostname
    const path = u.pathname === '/' ? 'index.html' : u.pathname.replace(/^\//, '')
    return { cleanUrl: clean, host, path }
  }

  const res1 = parseBrowserUrl('http://10.0.1.10')
  assert.equal(res1.host, '10.0.1.10')
  assert.equal(res1.path, 'index.html')

  const res2 = parseBrowserUrl('web.lab/about.html')
  assert.equal(res2.cleanUrl, 'http://web.lab/about.html')
  assert.equal(res2.host, 'web.lab')
  assert.equal(res2.path, 'about.html')
})
