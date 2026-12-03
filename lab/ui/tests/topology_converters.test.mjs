import test from 'node:test'
import assert from 'node:assert/strict'
import {
  CONVERTER_FORMATS,
  detectFormatFromContent,
  detectFormatFromFilename,
  summarizeProject,
} from '../.test-build/topologyConverters.js'

test('Topology Converters: metadata formats specification', () => {
  assert.equal(CONVERTER_FORMATS.length, 5)
  const ids = CONVERTER_FORMATS.map((f) => f.id)
  assert.deepEqual(ids, ['clab', 'graphml', 'dot', 'cml', 'cisco'])

  for (const fmt of CONVERTER_FORMATS) {
    assert.ok(fmt.name && fmt.name.length > 0)
    assert.ok(fmt.ext && fmt.ext.startsWith('.'))
    assert.ok(fmt.badge && fmt.badge.length > 0)
    assert.ok(fmt.description && fmt.description.length > 0)
    assert.ok(fmt.accept && fmt.accept.length > 0)
    assert.ok(fmt.mime && fmt.mime.length > 0)
    assert.ok(fmt.sampleSnippet && fmt.sampleSnippet.length > 10)
  }
})

test('Topology Converters: detect format from filename extension', () => {
  assert.equal(detectFormatFromFilename('datacenter.clab.yml'), 'clab')
  assert.equal(detectFormatFromFilename('datacenter.clab.yaml'), 'clab')
  assert.equal(detectFormatFromFilename('backbone.graphml'), 'graphml')
  assert.equal(detectFormatFromFilename('diagram.dot'), 'dot')
  assert.equal(detectFormatFromFilename('graph.gv'), 'dot')
  assert.equal(detectFormatFromFilename('cml_topology.yaml'), 'cml')
  assert.equal(detectFormatFromFilename('ccna_lab.pkt'), 'cisco')
  assert.equal(detectFormatFromFilename('ccna_lab.pka'), 'cisco')
  assert.equal(detectFormatFromFilename('network.xml'), 'graphml')
  assert.equal(detectFormatFromFilename('notes.txt'), null)
})

test('Topology Converters: detect format from content heuristics', () => {
  // GraphML
  const graphmlXml = `<?xml version="1.0" encoding="UTF-8"?>
<graphml xmlns="http://graphml.graphdrawing.org/xmlns">
  <graph id="G" edgedefault="undirected">
    <node id="r1"/>
  </graph>
</graphml>`
  assert.equal(detectFormatFromContent(graphmlXml), 'graphml')

  // Cisco PKT
  const ciscoXml = `<?xml version="1.0" encoding="utf-8"?>
<PACKETTRACER5_SAVED_NETWORK version="1.0">
  <NETWORK><DEVICES></DEVICES></NETWORK>
</PACKETTRACER5_SAVED_NETWORK>`
  assert.equal(detectFormatFromContent(ciscoXml), 'cisco')

  // Graphviz DOT
  const dotStr = `graph "campus_net" {
  "r1" [shape=box3d];
  "s1" [shape=box];
  "r1" -- "s1";
}`
  assert.equal(detectFormatFromContent(dotStr), 'dot')

  const digraphStr = `digraph "directed_flow" {
  "a" -> "b";
}`
  assert.equal(detectFormatFromContent(digraphStr), 'dot')

  // Containerlab
  const clabYaml = `name: test_lab
topology:
  nodes:
    r1:
      kind: frr
      image: frrouting/frr:latest
    s1:
      kind: ovs-bridge
  links:
    - endpoints: ["r1:eth1", "s1:eth1"]`
  assert.equal(detectFormatFromContent(clabYaml), 'clab')

  // CML / GNS3
  const cmlYaml = `lab:
  title: enterprise_core
nodes:
  - id: n1
    label: Core_Rtr
    node_definition: csr1000v`
  assert.equal(detectFormatFromContent(cmlYaml), 'cml')

  // Empty or unrecognized
  assert.equal(detectFormatFromContent(''), null)
  assert.equal(detectFormatFromContent('hello world plain text'), null)
})

test('Topology Converters: summarize project metadata and device counts', () => {
  const sampleProject = {
    name: 'enterprise_lab',
    devices: {
      r1: { type: 'router', id: 1, x: 100, y: 100 },
      r2: { type: 'router', id: 2, x: 200, y: 100 },
      s1: { type: 'switch', id: 3, x: 150, y: 200 },
      pc1: { type: 'host', id: 4, x: 100, y: 300 },
      pc2: { type: 'host', id: 5, x: 200, y: 300 },
      srv1: { type: 'server', id: 6, x: 300, y: 300 },
    },
    links: {
      l1: { a: { dev: 'r1', port: 1 }, b: { dev: 's1', port: 1 } },
      l2: { a: { dev: 'r2', port: 1 }, b: { dev: 's1', port: 2 } },
      l3: { a: { dev: 'pc1', port: 1 }, b: { dev: 's1', port: 3 } },
      l4: { a: { dev: 'pc2', port: 1 }, b: { dev: 's1', port: 4 } },
      l5: { a: { dev: 'srv1', port: 1 }, b: { dev: 's1', port: 5 } },
    },
  }

  const summary = summarizeProject(sampleProject)
  assert.equal(summary.totalDevices, 6)
  assert.equal(summary.totalLinks, 5)
  assert.equal(summary.byType.router, 2)
  assert.equal(summary.byType.switch, 1)
  assert.equal(summary.byType.host, 2)
  assert.equal(summary.byType.server, 1)
  assert.equal(summary.deviceNames.length, 6)
})
