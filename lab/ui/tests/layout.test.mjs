import assert from 'node:assert/strict'
import test from 'node:test'
import {
  hierarchicalLayout,
  forceDirectedLayout,
  circularLayout,
} from '../.test-build/layout.js'

test('hierarchicalLayout properly ranks Core -> Switch -> Host in TB direction', () => {
  const project = {
    version: 1,
    name: 'test_hierarchy',
    devices: {
      r1: { id: 1, type: 'router', x: 0, y: 0 },
      s1: { id: 2, type: 'switch', x: 0, y: 0 },
      pc1: { id: 3, type: 'host', x: 0, y: 0 },
      pc2: { id: 4, type: 'host', x: 0, y: 0 },
    },
    links: {
      l1: { a: { dev: 'r1', port: 1 }, b: { dev: 's1', port: 1 } },
      l2: { a: { dev: 's1', port: 2 }, b: { dev: 'pc1', port: 1 } },
      l3: { a: { dev: 's1', port: 3 }, b: { dev: 'pc2', port: 1 } },
    },
  }

  const coords = hierarchicalLayout(project, 'TB')
  assert.equal(Object.keys(coords).length, 4)

  // In TB direction, router Y < switch Y < host Y
  assert.ok(coords.r1.y < coords.s1.y)
  assert.ok(coords.s1.y < coords.pc1.y)
  assert.equal(coords.pc1.y, coords.pc2.y)
  // Hosts horizontally separated
  assert.notEqual(coords.pc1.x, coords.pc2.x)
})

test('hierarchicalLayout ranks laptop, workstation, ipphone, smartphone, tablet, iot as leaf nodes', () => {
  const project = {
    version: 1,
    name: 'test_devices_hierarchy',
    devices: {
      r1: { id: 1, type: 'router', x: 0, y: 0 },
      s1: { id: 2, type: 'switch', x: 0, y: 0 },
      lap1: { id: 3, type: 'laptop', x: 0, y: 0 },
      ws1: { id: 4, type: 'workstation', x: 0, y: 0 },
      phone1: { id: 5, type: 'ipphone', x: 0, y: 0 },
      sp1: { id: 6, type: 'smartphone', x: 0, y: 0 },
      tab1: { id: 7, type: 'tablet', x: 0, y: 0 },
      iot1: { id: 8, type: 'iot', x: 0, y: 0 },
    },
    links: {
      l1: { a: { dev: 'r1', port: 1 }, b: { dev: 's1', port: 1 } },
      l2: { a: { dev: 's1', port: 2 }, b: { dev: 'lap1', port: 1 } },
      l3: { a: { dev: 's1', port: 3 }, b: { dev: 'ws1', port: 1 } },
      l4: { a: { dev: 's1', port: 4 }, b: { dev: 'phone1', port: 1 } },
      l5: { a: { dev: 's1', port: 5 }, b: { dev: 'sp1', port: 1 } },
      l6: { a: { dev: 's1', port: 6 }, b: { dev: 'tab1', port: 1 } },
      l7: { a: { dev: 's1', port: 7 }, b: { dev: 'iot1', port: 1 } },
    },
  }

  const coords = hierarchicalLayout(project, 'TB')
  assert.equal(Object.keys(coords).length, 8)

  // Router Y < switch Y < leaf devices Y
  assert.ok(coords.r1.y < coords.s1.y)
  assert.ok(coords.s1.y < coords.lap1.y)
  assert.equal(coords.lap1.y, coords.ws1.y)
  assert.equal(coords.ws1.y, coords.phone1.y)
  assert.equal(coords.phone1.y, coords.sp1.y)
  assert.equal(coords.sp1.y, coords.tab1.y)
  assert.equal(coords.tab1.y, coords.iot1.y)
})

test('hierarchicalLayout works with LR direction', () => {
  const project = {
    version: 1,
    name: 'test_lr',
    devices: {
      r1: { id: 1, type: 'router', x: 0, y: 0 },
      pc1: { id: 2, type: 'host', x: 0, y: 0 },
    },
    links: {
      l1: { a: { dev: 'r1', port: 1 }, b: { dev: 'pc1', port: 1 } },
    },
  }

  const coords = hierarchicalLayout(project, 'LR')
  assert.ok(coords.r1.x < coords.pc1.x)
})

test('forceDirectedLayout repels nodes and keeps them bounded', () => {
  const project = {
    version: 1,
    name: 'test_force',
    devices: {
      a: { id: 1, type: 'switch', x: 0, y: 0 },
      b: { id: 2, type: 'switch', x: 0, y: 0 },
      c: { id: 3, type: 'switch', x: 0, y: 0 },
    },
    links: {
      l1: { a: { dev: 'a', port: 1 }, b: { dev: 'b', port: 1 } },
      l2: { a: { dev: 'b', port: 2 }, b: { dev: 'c', port: 1 } },
    },
  }

  const coords = forceDirectedLayout(project, 60, 1000, 800)
  assert.equal(Object.keys(coords).length, 3)

  // Nodes must not overlap
  assert.ok(coords.a.x !== coords.b.x || coords.a.y !== coords.b.y)
  assert.ok(coords.b.x !== coords.c.x || coords.b.y !== coords.c.y)

  // Coordinates must be positive
  assert.ok(coords.a.x > 0 && coords.a.y > 0)
  assert.ok(coords.b.x > 0 && coords.b.y > 0)
  assert.ok(coords.c.x > 0 && coords.c.y > 0)
})

test('circularLayout positions nodes in equidistant circle', () => {
  const project = {
    version: 1,
    name: 'test_circular',
    devices: {
      r1: { id: 1, type: 'router', x: 0, y: 0 },
      r2: { id: 2, type: 'router', x: 0, y: 0 },
      r3: { id: 3, type: 'router', x: 0, y: 0 },
      r4: { id: 4, type: 'router', x: 0, y: 0 },
    },
    links: {
      l1: { a: { dev: 'r1' }, b: { dev: 'r2' } },
      l2: { a: { dev: 'r2' }, b: { dev: 'r3' } },
      l3: { a: { dev: 'r3' }, b: { dev: 'r4' } },
      l4: { a: { dev: 'r4' }, b: { dev: 'r1' } },
    },
  }

  const radius = 250
  const coords = circularLayout(project, radius)
  assert.equal(Object.keys(coords).length, 4)

  const xs = Object.values(coords).map((c) => c.x)
  const ys = Object.values(coords).map((c) => c.y)
  const cx = (Math.min(...xs) + Math.max(...xs)) / 2
  const cy = (Math.min(...ys) + Math.max(...ys)) / 2

  for (const pos of Object.values(coords)) {
    const dist = Math.sqrt((pos.x - cx) ** 2 + (pos.y - cy) ** 2)
    assert.ok(Math.abs(dist - radius) <= 2)
  }
})
