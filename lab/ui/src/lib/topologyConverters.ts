/**
 * Universal Network Topology Converters Helper (Containerlab, GraphML, Graphviz DOT, CML, Cisco).
 */

export type ConverterFormat = 'clab' | 'graphml' | 'dot' | 'cml' | 'cisco'

export interface FormatSpec {
  id: ConverterFormat
  name: string
  ext: string
  badge: string
  category: string
  description: string
  accept: string
  mime: string
  sampleSnippet: string
}

export const CONVERTER_FORMATS: FormatSpec[] = [
  {
    id: 'clab',
    name: 'Containerlab',
    ext: '.clab.yml',
    badge: 'Docker & FRR',
    category: 'Zamonaviy Konteyner',
    description: 'Containerlab YAML (.clab.yml): FRR routerlar, Open vSwitch bridge-lar, Linux hostlar va bogʻlamalar.',
    accept: '.clab.yml,.clab.yaml,.yml,.yaml',
    mime: 'application/x-yaml',
    sampleSnippet: `name: my_netlab_topo
topology:
  nodes:
    r1:
      kind: linux
      image: frrouting/frr:latest
    s1:
      kind: ovs-bridge
    pc1:
      kind: linux
      image: alpine:latest
  links:
    - endpoints: ["r1:eth1", "s1:eth1"]
    - endpoints: ["pc1:eth1", "s1:eth2"]`,
  },
  {
    id: 'graphml',
    name: 'GraphML',
    ext: '.graphml',
    badge: 'Akademik & Gephi / yEd',
    category: 'Ilmiy va Vizual XML',
    description: 'Standart akademik va Gephi/yEd GraphML formati. Tugun koordinatalari, turlari va bogʻlama parametrlari.',
    accept: '.graphml,.xml',
    mime: 'application/xml',
    sampleSnippet: `<?xml version="1.0" encoding="UTF-8"?>
<graphml xmlns="http://graphml.graphdrawing.org/xmlns">
  <key id="d_label" for="node" attr.name="label" attr.type="string"/>
  <key id="d_type" for="node" attr.name="type" attr.type="string"/>
  <graph id="G" edgedefault="undirected">
    <node id="r1"><data key="d_type">router</data></node>
    <node id="s1"><data key="d_type">switch</data></node>
    <edge id="e1" source="r1" target="s1"/>
  </graph>
</graphml>`,
  },
  {
    id: 'dot',
    name: 'Graphviz DOT',
    ext: '.dot',
    badge: 'DOT & Neato',
    category: 'Diagramma Dasturi',
    description: 'Graphviz DOT diagramma kodi: Qurilma turlari boʻyicha shakllar, ranglar, IP manzillar va port bogʻlamalari.',
    accept: '.dot,.gv,.txt',
    mime: 'text/vnd.graphviz',
    sampleSnippet: `graph "netlab_topology" {
  graph [layout=neato, overlap=false, splines=true];
  "r1" [label="r1\\n[router]\\n10.0.1.1/24", shape=box3d, fillcolor="#dbeafe"];
  "s1" [label="s1\\n[switch]", shape=box, fillcolor="#e0e7ff"];
  "r1" -- "s1" [taillabel="eth1", headlabel="eth1"];
}`,
  },
  {
    id: 'cml',
    name: 'Cisco CML / GNS3',
    ext: '.yaml',
    badge: 'CML 2.x & GNS3',
    category: 'Virtual Emulyator',
    description: 'Cisco Modeling Labs (CML 2.x) va GNS3 loyihalari uchun YAML topologiyasi va Cisco IOS buyruqlari.',
    accept: '.yaml,.yml',
    mime: 'application/x-yaml',
    sampleSnippet: `lab:
  title: cml_topology
nodes:
  - id: n1
    label: r1
    node_definition: csr1000v
links:
  - n1: n1
    n2: n2`,
  },
  {
    id: 'cisco',
    name: 'Cisco Packet Tracer',
    ext: '.pkt',
    badge: 'Packet Tracer .pkt',
    category: 'Taʼlim Simulyatori',
    description: 'Cisco Packet Tracer (.pkt/.pka XML) fayllari: Cisco IOS routerlar, switchlar va VLAN-lar.',
    accept: '.pkt,.pka,.xml',
    mime: 'application/xml',
    sampleSnippet: `<?xml version="1.0" encoding="utf-8"?>
<PACKETTRACER5_SAVED_NETWORK version="1.0">
  <NETWORK>
    <DEVICES>
      <DEVICE><NAME>Router0</NAME><TYPE>router</TYPE></DEVICE>
    </DEVICES>
  </NETWORK>
</PACKETTRACER5_SAVED_NETWORK>`,
  },
]

/**
 * Detect converter format from text content heuristics.
 */
export function detectFormatFromContent(text: string): ConverterFormat | null {
    const trimmed = text.trim()
    if (!trimmed) return null

    if (trimmed.includes('<graphml') || (trimmed.startsWith('<?xml') && trimmed.includes('<graph'))) {
        return 'graphml'
    }
    if (trimmed.includes('<PACKETTRACER') || trimmed.includes('<PACKETTRACER5_SAVED_NETWORK')) {
        return 'cisco'
    }
    if (
        trimmed.startsWith('graph ') ||
        trimmed.startsWith('digraph ') ||
        trimmed.startsWith('strict graph ') ||
        trimmed.startsWith('strict digraph ') ||
        (trimmed.includes('graph "') && trimmed.includes(' -- '))
    ) {
        return 'dot'
    }
    if (trimmed.includes('kind:') || (trimmed.includes('topology:') && trimmed.includes('nodes:'))) {
        return 'clab'
    }
    if (trimmed.includes('node_definition:') || (trimmed.includes('lab:') && trimmed.includes('title:'))) {
        return 'cml'
    }

    return null
}

/**
 * Detect converter format from filename extension.
 */
export function detectFormatFromFilename(filename: string): ConverterFormat | null {
    const lower = filename.toLowerCase()
    if (lower.endsWith('.clab.yml') || lower.endsWith('.clab.yaml')) return 'clab'
    if (lower.endsWith('.graphml')) return 'graphml'
    if (lower.endsWith('.dot') || lower.endsWith('.gv')) return 'dot'
    if (lower.endsWith('.pkt') || lower.endsWith('.pka')) return 'cisco'
    if (lower.endsWith('.yaml') || lower.endsWith('.yml')) return 'cml'
    if (lower.endsWith('.xml')) return 'graphml'
    return null
}

export interface ProjectSummary {
    totalDevices: number
    totalLinks: number
    byType: Record<string, number>
    deviceNames: string[]
}

/**
 * Produce summary statistics from a NetLab project object.
 */
export function summarizeProject(project: any): ProjectSummary {
    const devices = project?.devices || {}
    const links = project?.links || {}

    const totalDevices = Object.keys(devices).length
    const totalLinks = Object.keys(links).length
    const byType: Record<string, number> = {}
    const deviceNames: string[] = []

    for (const [name, dev] of Object.entries(devices) as [string, any][]) {
        deviceNames.push(name)
        const t = dev?.type || 'unknown'
        byType[t] = (byType[t] || 0) + 1
    }

    return { totalDevices, totalLinks, byType, deviceNames }
}

/**
 * Helper to download text content as a file with specified MIME type.
 */
export function downloadFile(content: string, filename: string, mimeType: string = 'text/plain') {
    const blob = new Blob([content], { type: mimeType })
    const url = URL.createObjectURL(blob)
    const a = document.createElement('a')
    a.href = url
    a.download = filename
    document.body.appendChild(a)
    a.click()
    document.body.removeChild(a)
    setTimeout(() => URL.revokeObjectURL(url), 2000)
}
