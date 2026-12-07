import type { CollectionMode, StatDef, StatGroup, StatRegistry } from './types.js'
import { OPNET_CONTRACT_VERSION } from './types.js'

const RATE: CollectionMode = { capture: 'bucket', bucket: 'sum_per_time', every: { kind: 'total', n: 100 } }
const AVG: CollectionMode = { capture: 'bucket', bucket: 'mean', every: { kind: 'total', n: 100 } }
const ALL: CollectionMode = { capture: 'all' }

function def(group: string, name: string, unit: string, scope: StatDef['scope'], kind: StatDef['kind'], availability: StatDef['availability'], mode: CollectionMode, description?: string): StatDef {
  return { id: `${group}.${name}`, group, name, unit, scope, kind, availability, default_mode: mode, description }
}

/**
 * Built-in registry used when GET /api/opnet/v1/statistics is not served (client.ts).
 * "available" entries are derivable from the result JSON NetLab already stores
 * (see stats.ts). "planned" entries are OPNET statistic names NetLab does not collect yet;
 * they are listed so the Choose Statistics tree shows the OPNET vocabulary, but are disabled.
 */
export const BUILTIN_STATS: StatDef[] = [
  def('Traffic Sink', 'Throughput', 'bits/sec', 'flow', 'both', 'available', RATE, 'Per-flow received throughput (flow series thr_bps).'),
  def('Traffic Sink', 'End-to-End Delay', 'sec', 'flow', 'both', 'available', AVG, 'One-way delay of a flow (delay_ms / 1000).'),
  def('Traffic Sink', 'Delay Variation', 'sec', 'flow', 'both', 'available', AVG, 'Jitter of a flow (jitter_ms / 1000).'),
  def('Traffic Sink', 'Packet Loss', '%', 'flow', 'both', 'available', AVG, 'Loss percentage of a flow (loss_pct).'),
  def('TCP Connection', 'Segment Round Trip Time', 'sec', 'flow', 'both', 'available', AVG, 'RTT of TCP / ping flows (rtt_ms / 1000).'),
  def('point-to-point', 'Utilization', 'fraction', 'link', 'both', 'available', AVG, 'Link utilisation 0..1 (links[].util).'),
  def('point-to-point', 'Throughput (a to b)', 'bits/sec', 'link', 'both', 'available', RATE, 'Link throughput in a-to-b direction (ab_bps).'),
  def('point-to-point', 'Throughput (b to a)', 'bits/sec', 'link', 'both', 'available', RATE, 'Link throughput in b-to-a direction (ba_bps).'),
  def('point-to-point', 'Queue Size (a to b)', 'packets', 'link', 'both', 'available', AVG, 'Egress queue backlog (queue_ab).'),
  def('point-to-point', 'Queue Size (b to a)', 'packets', 'link', 'both', 'available', AVG, 'Egress queue backlog (queue_ba).'),
  def('IP', 'Routing Table Size', 'routes', 'node', 'both', 'available', ALL, 'Number of routes in the node FIB (nodes[].routes).'),
  def('IP', 'Traffic Received', 'packets/sec', 'node', 'both', 'available', RATE, 'rx_pps of an L3 node.'),
  def('IP', 'Traffic Sent', 'packets/sec', 'node', 'both', 'available', RATE, 'tx_pps of an L3 node.'),
  def('IP', 'Traffic Forwarded', 'packets/sec', 'node', 'both', 'available', RATE, 'fwd_pps of an L3 node.'),
  def('IP', 'Traffic Dropped (No Route)', 'packets/sec', 'node', 'both', 'available', RATE, 'noroute counter rate.'),
  def('Routing', 'Convergence Duration', 'sec', 'global', 'scalar', 'available', ALL, 'Time from a topology event to the last route change (convergence[].converged_s). NetLab name; OPNET: ospf.Router Convergence Duration.'),
  def('Voice', 'MOS Value', 'MOS', 'flow', 'scalar', 'available', ALL, 'E-model MOS of a VoIP app (apps[].avg_mos).'),
  def('HTTP', 'Page Response Time', 'sec', 'flow', 'scalar', 'available', ALL, 'Average page time of an HTTP app (apps[].avg_page_s).'),
  def('Ftp', 'Download Response Time', 'sec', 'flow', 'scalar', 'available', ALL, 'FTP transfer time (apps[].transfer_s).'),
  // planned: OPNET names with no NetLab collector yet (doc 04 backlog)
  def('TCP', 'Retransmission Count', 'count', 'node', 'both', 'planned', RATE, 'Needs ss -ti / eBPF collector in result JSON.'),
  def('TCP Connection', 'Congestion Window Size', 'bytes', 'flow', 'vector', 'planned', ALL, 'tcp_info_collector exists live; not stored in run results yet.'),
  def('TCP Connection', 'Flight Size', 'bytes', 'flow', 'vector', 'planned', ALL),
  def('TCP Connection', 'Retransmission Timeout', 'sec', 'flow', 'vector', 'planned', ALL),
  def('OSPF', 'Traffic Sent', 'bits/sec', 'node', 'both', 'planned', RATE, 'Needs per-protocol pcap accounting.'),
  def('OSPF Advanced', 'Hello Traffic Sent', 'pkts/sec', 'node', 'both', 'planned', RATE),
  def('OSPF Advanced', 'Retransmission Traffic Sent', 'pkts/sec', 'node', 'both', 'planned', RATE),
  def('Ethernet', 'Load', 'bits/sec', 'node', 'both', 'planned', RATE),
  def('Ethernet', 'Collision Count', 'count', 'node', 'both', 'planned', RATE),
  def('Wireless LAN', 'Throughput', 'bits/sec', 'node', 'both', 'planned', RATE),
  def('Video Conferencing', 'Packet Delay Variation', 'sec', 'flow', 'both', 'planned', AVG),
]

export function groupStats(stats: StatDef[]): StatGroup[] {
  const map = new Map<string, StatDef[]>()
  for (const s of stats) {
    if (!map.has(s.group)) map.set(s.group, [])
    map.get(s.group)!.push(s)
  }
  return [...map.entries()].map(([group, list]) => ({ group, stats: list }))
}

export function builtinRegistry(): StatRegistry {
  return { version: OPNET_CONTRACT_VERSION, groups: groupStats(BUILTIN_STATS) }
}

export function flattenRegistry(reg: StatRegistry): StatDef[] {
  return reg.groups.flatMap((g) => g.stats)
}

/** label printed in OPNET style: "<Group>.<Name> (<unit>)" */
export const statLabel = (s: Pick<StatDef, 'group' | 'name' | 'unit'>) => `${s.group}.${s.name}${s.unit ? ` (${s.unit})` : ''}`

/** Light structural check of a registry received from the backend, so a bad response falls back. */
export function isRegistry(x: unknown): x is StatRegistry {
  if (!x || typeof x !== 'object') return false
  const r = x as StatRegistry
  if (r.version !== OPNET_CONTRACT_VERSION || !Array.isArray(r.groups)) return false
  return r.groups.every((g) => g && typeof g.group === 'string' && Array.isArray(g.stats) && g.stats.every((s) => typeof s.id === 'string' && typeof s.unit === 'string' && !!s.default_mode))
}
