import test from 'node:test'
import assert from 'node:assert/strict'

function getDeviceShellsAndDefault(deviceType) {
  const isEndDevice = ['host', 'laptop', 'workstation', 'server', 'smartphone', 'tablet', 'iot'].includes(deviceType)
  const shells = (deviceType === 'router' || deviceType === 'sdnrouter')
    ? [['cisco', 'Cisco IOS CLI'], ['vtysh', 'vtysh (FRR CLI)'], ['bash', 'bash']]
    : deviceType === 'switch'
    ? [['cisco', 'Cisco IOS CLI (IOS-XE)'], ['bash', 'bash']]
    : deviceType === 'p4switch'
    ? [['cisco', 'Cisco IOS CLI'], ['cli', 'simple_switch_CLI'], ['bash', 'bash']]
    : deviceType === 'ipphone'
    ? [['cisco', 'Cisco Unified Phone CLI'], ['bash', 'bash']]
    : isEndDevice
    ? [['default', 'bash'], ['cisco', 'Cisco IOS CLI']]
    : [['cisco', 'Cisco IOS CLI'], ['default', 'bash']]
  const defaultShell = isEndDevice ? 'default' : shells[0][0]
  return { shells, defaultShell }
}

test('Terminal Shell: End-devices default to Linux bash ("default")', () => {
  const endDeviceTypes = ['host', 'laptop', 'workstation', 'server', 'smartphone', 'tablet', 'iot']
  for (const t of endDeviceTypes) {
    const { shells, defaultShell } = getDeviceShellsAndDefault(t)
    assert.equal(defaultShell, 'default', `Device type ${t} must default to shell 'default'`)
    assert.equal(shells[0][0], 'default', `Device type ${t} first shell option must be 'default'`)
    assert.equal(shells[0][1], 'bash')
    assert(shells.some(([sh]) => sh === 'cisco'), `Device type ${t} should still offer 'cisco' option in dropdown`)
  }
})

test('Terminal Shell: Network devices default to Cisco IOS CLI ("cisco")', () => {
  const netDeviceTypes = ['router', 'sdnrouter', 'switch', 'p4switch', 'ipphone']
  for (const t of netDeviceTypes) {
    const { shells, defaultShell } = getDeviceShellsAndDefault(t)
    assert.equal(defaultShell, 'cisco', `Network device ${t} must default to shell 'cisco'`)
    assert.equal(shells[0][0], 'cisco', `Network device ${t} first shell option must be 'cisco'`)
  }
})
