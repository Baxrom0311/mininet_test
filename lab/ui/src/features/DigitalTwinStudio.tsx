import { useEffect, useState } from 'react'
import {
  Activity,
  AlertOctagon,
  AlertTriangle,
  ArrowRight,
  Award,
  BookOpen,
  CheckCircle2,
  Cpu,
  Flame,
  GraduationCap,
  RefreshCw,
  Scissors,
  ShieldAlert,
  Sparkles,
  TrendingUp,
  XCircle,
} from 'lucide-react'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Card } from '@/components/ui/card'
import { Segmented } from '@/components/ui/tabs'
import { toast } from '@/components/ui/toast'
import { api, formatApiError } from '@/lib/api'
import { type Win, useStore } from '@/lib/store'
import { cn } from '@/lib/utils'
import { SDWANStudio } from './SDWANStudio'
import { WindowFrame } from './WindowFrame'

export function DigitalTwinStudio({ win }: { win?: Win }) {
  const [tab, setTab] = useState<'surge' | 'linkdown' | 'worstcase' | 'sdwan' | 'grader' | 'topology'>('surge')
  const [loading, setLoading] = useState(false)

  // Topology data
  const [topoData, setTopoData] = useState<any>(null)

  // Surge State
  const [multiplier, setMultiplier] = useState<number>(2.5)
  const [surgeReport, setSurgeReport] = useState<any>(null)

  // Link Down State
  const [selectedLink, setSelectedLink] = useState<string>('link_c1_spine')
  const [linkDownReport, setLinkDownReport] = useState<any>(null)

  // Worst-Case SPOF State
  const [worstCaseList, setWorstCaseList] = useState<any[]>([])

  // Grader State (Cisco NetAcad)
  const [labs, setLabs] = useState<any[]>([])
  const [selectedLabId, setSelectedLabId] = useState<string>('lab1')
  const [gradingLoading, setGradingLoading] = useState(false)
  const [gradeReport, setGradeReport] = useState<any>(null)

  const fetchTopology = async () => {
    try {
      const res = await api.get<any>('/api/twin/topology')
      setTopoData(res)
      if (res?.links?.length > 0 && !selectedLink) {
        setSelectedLink(res.links[0].link_id)
      }
    } catch {
      // Fallback
    }
  }

  const runSurge = async (m = multiplier) => {
    setLoading(true)
    try {
      const res = await api.post<any>('/api/twin/what-if/surge', { multiplier: m })
      setSurgeReport(res)
      toast(`Trafik ${m}x tahlil qilindi: ${res.overall_health || res.risk_level}`, 'ok')
    } catch (e: unknown) {
      toast(`Xatolik: ${formatApiError(e)}`, 'error')
    } finally {
      setLoading(false)
    }
  }

  const runLinkDown = async () => {
    if (!selectedLink) return
    setLoading(true)
    try {
      const res = await api.post<any>('/api/twin/what-if/link-down', { link_id: selectedLink })
      setLinkDownReport(res)
      toast(`'${selectedLink}' uzilishi simulyatsiya qilindi`, 'ok')
    } catch (e: unknown) {
      toast(`Xatolik: ${formatApiError(e)}`, 'error')
    } finally {
      setLoading(false)
    }
  }

  const runWorstCase = async () => {
    setLoading(true)
    try {
      const res = await api.get<any>('/api/twin/what-if/worst-case')
      setWorstCaseList(res.rankings || [])
      toast("N-1 kritik liniyalar tahlili yakunlandi", 'ok')
    } catch (e: unknown) {
      toast(`Xatolik: ${formatApiError(e)}`, 'error')
    } finally {
      setLoading(false)
    }
  }

  const fetchLabs = async () => {
    try {
      const res = await api.get<{ labs: any[] }>('/api/education/labs')
      setLabs(res.labs || [])
      if (res.labs?.length > 0 && !selectedLabId) {
        setSelectedLabId(res.labs[0].lab_id)
      }
    } catch {
      /* */
    }
  }

  const runGrading = async (useCanvasProject = false) => {
    setGradingLoading(true)
    try {
      let submission: any = {}
      if (useCanvasProject) {
        const currentProject = useStore.getState().project
        submission = {
          devices: currentProject.devices || {},
          links: currentProject.links || {},
        }
      } else {
        if (selectedLabId === 'lab1') {
          submission = {
            devices: {
              h1: { type: 'host', config: { interfaces: { eth0: { ip: '192.168.1.10/24', gateway: '192.168.1.1' } } } },
              h2: { type: 'host', config: { interfaces: { eth0: { ip: '192.168.2.10/24', gateway: '192.168.2.1' } } } },
              r1: {
                type: 'router',
                config: {
                  interfaces: {
                    eth0: { ip: '192.168.1.1/24' },
                    eth1: { ip: '10.0.0.1/30' },
                  },
                },
              },
              r2: {
                type: 'router',
                config: {
                  interfaces: {
                    eth0: { ip: '192.168.2.1/24' },
                    eth1: { ip: '10.0.0.2/30' },
                  },
                },
              },
            },
          }
        } else if (selectedLabId === 'lab2') {
          submission = {
            devices: {
              r1: {
                type: 'router',
                config: {
                  frr: {
                    daemons: ['ospfd', 'zebra'],
                    ospf: { router_id: '1.1.1.1', networks: [{ prefix: '10.0.0.0/24', area: '0.0.0.0' }] },
                    interfaces: { eth0: { ospf: { network_type: 'point-to-point', cost: 10 } } },
                  },
                },
              },
              r2: {
                type: 'router',
                config: {
                  frr: {
                    daemons: ['ospfd', 'zebra'],
                    ospf: { router_id: '2.2.2.2', networks: [{ prefix: '10.0.0.0/24', area: '0.0.0.0' }] },
                    interfaces: { eth0: { ospf: { network_type: 'point-to-point', cost: 10 } } },
                  },
                },
              },
            },
          }
        } else if (selectedLabId === 'lab3') {
          submission = {
            devices: {
              s1: {
                type: 'switch',
                config: {
                  vlans: { ports: { 's1-eth1': { mode: 'access', vlan: 10 }, 's1-eth2': { mode: 'trunk', allowed: [10, 20] } } },
                },
              },
              r1: {
                type: 'router',
                config: {
                  subinterfaces: { 'r1-eth0.10': { vlan: 10, ip: '192.168.10.1/24' }, 'r1-eth0.20': { vlan: 20, ip: '192.168.20.1/24' } },
                },
              },
            },
          }
        } else {
          submission = {
            devices: {
              r1: {
                type: 'router',
                config: {
                  firewall: {
                    default_policy: 'drop',
                    stateful: true,
                    rules: [
                      { proto: 'tcp', port: 22, action: 'accept' },
                      { proto: 'tcp', port: 80, action: 'accept' },
                      { proto: 'tcp', port: 23, action: 'drop' },
                    ],
                  },
                },
              },
            },
          }
        }
      }
      const res = await api.post<any>('/api/education/grade', {
        lab_id: selectedLabId,
        submission,
      })
      setGradeReport(res.report || res)
      toast(`Laboratoriya baholandi: ${res.total_score || res.percentage}/100 ball (${res.grade_letter || 'Baho'})`, 'ok')
    } catch (e: unknown) {
      toast(`Baholashda xatolik: ${formatApiError(e)}`, 'error')
    } finally {
      setGradingLoading(false)
    }
  }

  useEffect(() => {
    fetchTopology()
    runSurge(2.0)
    runWorstCase()
    fetchLabs()
  }, [])

  const links = topoData?.links || []
  const nodes = topoData?.nodes || []

  const bodyContent = (
    <div className="flex h-full min-h-0 flex-1 flex-col overflow-hidden bg-background/50">
      {/* Top Bar */}
      <div className="flex flex-wrap items-center justify-between gap-2 border-b bg-card/40 px-3 py-2 shadow-sm">
        <Segmented
          value={tab}
          onChange={setTab}
          items={[
            { value: 'surge', label: 'Trafik O‘sishi (What-If)' },
            { value: 'linkdown', label: 'Magistral Uzilishi (Link Cut)' },
            { value: 'worstcase', label: 'N-1 Zaifliklar (SPOF)' },
            { value: 'sdwan', label: 'Multi-Cloud SD-WAN & Overlay' },
            { value: 'grader', label: 'Cisco NetAcad Avto-Baholovchi' },
            { value: 'topology', label: 'Egizak Topologiyasi' },
          ]}
        />

        <div className="flex items-center gap-2">
          <Badge variant="outline" className="border-indigo-500/30 text-indigo-400 font-mono text-[11px]">
            <Cpu className="mr-1 h-3 w-3" /> Digital Twin Solver
          </Badge>
          <Button size="xs" variant="ghost" onClick={fetchTopology}>
            <RefreshCw className="h-3 w-3" />
          </Button>
        </div>
      </div>

      {/* Main Content Area */}
      <div className="min-h-0 flex-1 overflow-auto p-4 space-y-4">
        {/* TAB 1: TRAFFIC SURGE ANALYSIS */}
        {tab === 'surge' && (
          <div className="space-y-4">
            {/* Surge Control Card */}
            <Card className="border-border bg-card/60 p-4 space-y-3">
              <div className="flex flex-wrap items-center justify-between gap-2 border-b pb-2">
                <div className="flex items-center gap-2 font-bold text-sm text-foreground">
                  <TrendingUp className="h-4 w-4 text-primary" /> Trafik O‘sishi (What-If Multiplier) Bashorati
                </div>
                <div className="flex items-center gap-1.5 font-mono text-xs">
                  {[1.5, 2.0, 3.0, 5.0, 10.0].map((val) => (
                    <Button
                      key={val}
                      size="xs"
                      variant={multiplier === val ? "default" : "outline"}
                      onClick={() => {
                        setMultiplier(val)
                        runSurge(val)
                      }}
                    >
                      {val}x
                    </Button>
                  ))}
                </div>
              </div>

              <div className="flex items-center gap-4 text-xs font-mono">
                <span className="text-muted-foreground">Kengaytirish darajasi:</span>
                <input
                  type="range"
                  min="1"
                  max="10"
                  step="0.5"
                  value={multiplier}
                  onChange={(e) => setMultiplier(parseFloat(e.target.value))}
                  onMouseUp={() => runSurge(multiplier)}
                  className="flex-1 accent-primary"
                />
                <span className="font-bold text-foreground w-12 text-right">{multiplier}x</span>
              </div>
            </Card>

            {/* Metrics Breakdown */}
            {surgeReport && (
              <div className="grid grid-cols-2 gap-3 md:grid-cols-4">
                <Card className="border-border bg-card/40 p-3">
                  <div className="text-[11px] text-muted-foreground flex items-center gap-1">
                    <Activity className="h-3 w-3 text-primary" /> Eng Yuqori Bandlik
                  </div>
                  <div className={cn(
                    "mt-1 font-mono text-xl font-bold",
                    surgeReport.metrics?.max_utilization_pct > 100 ? "text-red-400" : "text-emerald-400"
                  )}>
                    {surgeReport.metrics?.max_utilization_pct ?? 85}%
                  </div>
                </Card>

                <Card className="border-border bg-card/40 p-3">
                  <div className="text-[11px] text-muted-foreground flex items-center gap-1">
                    <Flame className="h-3 w-3 text-red-400" /> Yo'qotilgan Trafik
                  </div>
                  <div className="mt-1 font-mono text-xl font-bold text-foreground">
                    {surgeReport.total_dropped_traffic_mbps ?? surgeReport.metrics?.total_excess_loss_mbps ?? 0} <span className="text-xs font-normal">Mbps</span>
                  </div>
                </Card>

                <Card className="border-border bg-card/40 p-3">
                  <div className="text-[11px] text-muted-foreground flex items-center gap-1">
                    <AlertTriangle className="h-3 w-3 text-amber-400" /> Tiqilinch Liniyalar
                  </div>
                  <div className="mt-1 font-mono text-xl font-bold text-amber-300">
                    {surgeReport.congested_links_count ?? surgeReport.predicted_congestion_links?.length ?? 0} <span className="text-xs font-normal">link</span>
                  </div>
                </Card>

                <Card className={cn(
                  "p-3 border",
                  surgeReport.risk_level === 'CRITICAL' ? "border-red-500/40 bg-red-950/20" : "border-border bg-card/40"
                )}>
                  <div className="text-[11px] text-muted-foreground flex items-center gap-1">
                    <ShieldAlert className="h-3 w-3" /> Xavf Darajasi
                  </div>
                  <div className="mt-1 font-mono text-sm font-bold flex items-center gap-1">
                    <Badge variant={surgeReport.risk_level === 'CRITICAL' ? 'destructive' : 'outline'} className="text-[10px]">
                      {surgeReport.risk_level || 'LOW'}
                    </Badge>
                  </div>
                </Card>
              </div>
            )}

            {/* Congested Links & Bufferbloat Details */}
            {surgeReport?.predicted_congestion_links?.length > 0 && (
              <Card className="border-border bg-card/60 p-4 space-y-2">
                <div className="font-bold text-sm text-foreground flex items-center gap-2">
                  <AlertOctagon className="h-4 w-4 text-red-400" /> Tiqilinch Liniyalar va Bufferbloat Dinamikasi
                </div>
                <div className="overflow-x-auto">
                  <table className="w-full text-left font-mono text-xs">
                    <thead className="border-b border-border/50 text-muted-foreground text-[11px]">
                      <tr>
                        <th className="py-1.5">Liniya ID</th>
                        <th>Yo'nalish</th>
                        <th>O'tkazuvchanlik</th>
                        <th>Kutilgan Yuk</th>
                        <th>Bandlik</th>
                        <th>Kechikish (Navbat)</th>
                        <th>Xavf</th>
                      </tr>
                    </thead>
                    <tbody className="divide-y divide-border/20">
                      {surgeReport.predicted_congestion_links.map((c: any, idx: number) => (
                        <tr key={idx} className="hover:bg-muted/30">
                          <td className="py-2 text-primary font-bold">{c.link_id}</td>
                          <td className="text-foreground">{c.source} ➔ {c.target}</td>
                          <td className="text-muted-foreground">{c.bandwidth_mbps} Mbps</td>
                          <td className="font-bold text-foreground">{c.predicted_load_mbps} Mbps</td>
                          <td className={cn("font-bold", c.utilization_pct > 100 ? "text-red-400" : "text-amber-400")}>
                            {c.utilization_pct}%
                          </td>
                          <td className="text-cyan-300 font-bold">+{c.estimated_queue_delay_ms} ms</td>
                          <td>
                            <Badge variant={c.bufferbloat_risk === 'critical' ? 'destructive' : 'outline'} className="text-[10px] uppercase">
                              {c.bufferbloat_risk}
                            </Badge>
                          </td>
                        </tr>
                      ))}
                    </tbody>
                  </table>
                </div>
              </Card>
            )}

            {/* Recommendations */}
            {surgeReport?.recommendations?.length > 0 && (
              <Card className="border-indigo-500/20 bg-indigo-950/20 p-4 space-y-2">
                <div className="font-bold text-sm text-indigo-300 flex items-center gap-2">
                  <Sparkles className="h-4 w-4 text-indigo-400" /> Raqamli Egizak Tavsiyalari (AI Hardening)
                </div>
                <ul className="list-disc pl-5 text-xs text-muted-foreground space-y-1 font-mono">
                  {surgeReport.recommendations.map((rec: string, idx: number) => (
                    <li key={idx} className="text-foreground/90">{rec}</li>
                  ))}
                </ul>
              </Card>
            )}
          </div>
        )}

        {/* TAB 2: LINK CUT SIMULATOR */}
        {tab === 'linkdown' && (
          <div className="space-y-4">
            <Card className="border-border bg-card/60 p-4 space-y-3">
              <div className="flex items-center justify-between border-b pb-2">
                <div className="flex items-center gap-2 font-bold text-sm text-foreground">
                  <Scissors className="h-4 w-4 text-red-400" /> Magistral Liniyani Uzish (Link Cut) Simulyatsiyasi
                </div>
              </div>

              <div className="flex flex-wrap items-center gap-2">
                <select
                  value={selectedLink}
                  onChange={(e) => setSelectedLink(e.target.value)}
                  className="h-8 rounded border border-border bg-card px-2.5 text-xs font-mono text-foreground"
                >
                  {links.map((l: any) => (
                    <option key={l.link_id} value={l.link_id}>
                      {l.link_id} ({l.source} ➔ {l.target}, {l.bandwidth_mbps} Mbps)
                    </option>
                  ))}
                </select>
                <Button size="xs" variant="destructive" onClick={runLinkDown} disabled={loading}>
                  <Scissors className="mr-1 h-3 w-3" /> Liniyani Uzish & Qayta Marshrutlash
                </Button>
              </div>

              {linkDownReport && (
                <div className="rounded-lg border border-red-500/30 bg-red-950/20 p-3 space-y-2 font-mono text-xs">
                  <div className="flex justify-between border-b border-border/40 pb-1.5">
                    <span className="text-red-400 font-bold">Uzilgan Liniya: {linkDownReport.affected_links?.join(', ') || selectedLink}</span>
                    <span className="text-muted-foreground">Konvergentsiya Vaqti: <b>{linkDownReport.reroute_delay_ms} ms</b></span>
                  </div>
                  <div className="text-[11px] text-muted-foreground">
                    {linkDownReport.summary}
                  </div>
                </div>
              )}
            </Card>

            {/* Rerouted Flows Table */}
            {linkDownReport?.rerouted_flows?.length > 0 && (
              <Card className="border-border bg-card/60 p-4 space-y-2">
                <div className="font-bold text-sm text-foreground flex items-center gap-2">
                  <ArrowRight className="h-4 w-4 text-primary" /> Qayta Marshrutlangan Trafik Oqimlari
                </div>
                <div className="overflow-x-auto">
                  <table className="w-full text-left font-mono text-xs">
                    <thead className="border-b border-border/50 text-muted-foreground text-[11px]">
                      <tr>
                        <th className="py-1.5">Oqim ID</th>
                        <th>Boshlang'ich Yo'l</th>
                        <th>Yangi Zaxira Yo'l</th>
                        <th>Kechikish Farqi</th>
                        <th>Holat</th>
                      </tr>
                    </thead>
                    <tbody className="divide-y divide-border/20">
                      {linkDownReport.rerouted_flows.map((f: any, idx: number) => (
                        <tr key={idx} className="hover:bg-muted/30">
                          <td className="py-2 text-foreground font-bold">{f.flow_id}</td>
                          <td className="text-muted-foreground">{f.original_path?.join(' ➔ ')}</td>
                          <td className="text-emerald-400 font-bold">{f.alternate_path?.join(' ➔ ') || 'Uzildi (Stranded)'}</td>
                          <td className="text-cyan-300">
                            {f.latency_change_ms !== null ? `+${f.latency_change_ms} ms` : '∞'}
                          </td>
                          <td>
                            <Badge variant={f.status === 'stranded' ? 'destructive' : 'outline'} className="text-[10px]">
                              {f.status}
                            </Badge>
                          </td>
                        </tr>
                      ))}
                    </tbody>
                  </table>
                </div>
              </Card>
            )}
          </div>
        )}

        {/* TAB 3: WORST CASE SPOF RANKINGS */}
        {tab === 'worstcase' && (
          <div className="space-y-3">
            <div className="flex items-center justify-between">
              <div className="font-bold text-sm text-foreground flex items-center gap-2">
                <ShieldAlert className="h-4 w-4 text-red-400" /> N-1 Yagona Buzilish Nuqtalari (SPOF Contingency Rankings)
              </div>
              <Button size="xs" onClick={runWorstCase} disabled={loading}>
                <RefreshCw className="mr-1 h-3 w-3" /> Qayta Reytinglash
              </Button>
            </div>

            <div className="rounded-lg border border-border bg-card/60 p-3 overflow-x-auto">
              <table className="w-full text-left font-mono text-xs">
                <thead className="border-b border-border/50 text-muted-foreground text-[11px]">
                  <tr>
                    <th className="py-2">Reyting</th>
                    <th>Liniya</th>
                    <th>Tugunlar</th>
                    <th>Xavf Ko'rsatkichi (Severity)</th>
                    <th>Zaxira Yuk (Peak)</th>
                    <th>Izolyatsiya Xavfi</th>
                  </tr>
                </thead>
                <tbody className="divide-y divide-border/20">
                  {worstCaseList.map((item: any, idx: number) => (
                    <tr key={idx} className="hover:bg-muted/30">
                      <td className="py-2 font-bold text-foreground">#{item.rank || idx + 1}</td>
                      <td className="text-primary font-bold">{item.link_id}</td>
                      <td className="text-muted-foreground">{item.source} ➔ {item.target}</td>
                      <td className="font-bold text-red-400">{item.severity_score ?? item.impact_score}</td>
                      <td className="text-foreground">{item.max_utilization_pct}%</td>
                      <td>
                        <Badge
                          variant={item.risk_level === 'CRITICAL' ? 'destructive' : 'outline'}
                          className="text-[10px]"
                        >
                          {item.risk_level || 'MEDIUM'}
                        </Badge>
                      </td>
                    </tr>
                  ))}
                </tbody>
              </table>
            </div>
          </div>
        )}

        {/* TAB 4: TOPOLOGY GRAPH STATE */}
        {tab === 'topology' && (
          <div className="space-y-4">
            <div className="grid grid-cols-1 gap-3 md:grid-cols-3">
              <Card className="p-3 border-indigo-500/20 bg-indigo-950/20">
                <div className="text-[11px] text-muted-foreground">Tugunlar (Nodes)</div>
                <div className="mt-1 font-mono text-xl font-bold text-indigo-300">
                  {nodes.length} <span className="text-xs font-normal">element</span>
                </div>
              </Card>
              <Card className="p-3 border-border bg-card/40">
                <div className="text-[11px] text-muted-foreground">Liniyalar (Links)</div>
                <div className="mt-1 font-mono text-xl font-bold text-foreground">
                  {links.length} <span className="text-xs font-normal">kanal</span>
                </div>
              </Card>
              <Card className="p-3 border-border bg-card/40">
                <div className="text-[11px] text-muted-foreground">Faol Oqimlar</div>
                <div className="mt-1 font-mono text-xl font-bold text-foreground">
                  {topoData?.flow_count ?? topoData?.active_demands_count ?? 4}
                </div>
              </Card>
            </div>

            <div className="rounded-lg border border-border bg-card/60 p-3 overflow-x-auto">
              <table className="w-full text-left font-mono text-xs">
                <thead className="border-b border-border/50 text-muted-foreground text-[11px]">
                  <tr>
                    <th className="py-2">Liniya ID</th>
                    <th>Manba</th>
                    <th>Manzil</th>
                    <th>O'tkazuvchanlik</th>
                    <th>Joriy Yuk</th>
                    <th>Bandlik</th>
                    <th>Holat</th>
                  </tr>
                </thead>
                <tbody className="divide-y divide-border/20">
                  {links.map((l: any, idx: number) => (
                    <tr key={idx} className="hover:bg-muted/30">
                      <td className="py-2 text-primary font-bold">{l.link_id}</td>
                      <td className="text-foreground">{l.source}</td>
                      <td className="text-foreground">{l.target}</td>
                      <td className="text-muted-foreground">{l.bandwidth_mbps} Mbps</td>
                      <td className="text-foreground">{l.current_load_mbps} Mbps</td>
                      <td className={cn("font-bold", l.utilization_pct > 80 ? "text-red-400" : "text-emerald-400")}>
                        {l.utilization_pct}%
                      </td>
                      <td>
                        <Badge variant="outline" className="text-emerald-400 border-emerald-500/30 text-[10px]">
                          {l.status}
                        </Badge>
                      </td>
                    </tr>
                  ))}
                </tbody>
              </table>
            </div>
          </div>
        )}

        {/* TAB 4: MULTI-CLOUD SD-WAN & OVERLAY */}
        {tab === 'sdwan' && (
          <div className="space-y-4">
            <SDWANStudio />
          </div>
        )}

        {/* TAB 5: CISCO NETACAD AUTO-GRADER */}
        {tab === 'grader' && (
          <div className="space-y-4">
            {/* Lab Selection & Controls */}
            <Card className="border-border bg-card/60 p-4 space-y-3">
              <div className="flex flex-wrap items-center justify-between gap-2 border-b pb-2">
                <div className="flex items-center gap-2 font-bold text-sm text-foreground">
                  <GraduationCap className="h-5 w-5 text-indigo-400" />
                  <span>Cisco NetAcad Avtomatik Baholovchi (Interactive Auto-Grader)</span>
                </div>
                <div className="flex items-center gap-2">
                  <Button
                    size="xs"
                    variant="outline"
                    disabled={gradingLoading}
                    onClick={() => runGrading(false)}
                    title="Standart namunaviy topshiriq bo'yicha tekshirish"
                  >
                    <BookOpen className="mr-1.5 h-3.5 w-3.5 text-sky-400" />
                    Namunani Baholash
                  </Button>
                  <Button
                    size="xs"
                    variant="default"
                    disabled={gradingLoading}
                    onClick={() => runGrading(true)}
                    className="bg-indigo-600 hover:bg-indigo-500 text-white"
                    title="Kanvasdagi joriy loyihangizni tekshirish"
                  >
                    <Award className="mr-1.5 h-3.5 w-3.5" />
                    Joriy Topologiyani Baholash
                  </Button>
                </div>
              </div>

              {/* Lab Selector Pills */}
              <div className="grid grid-cols-1 md:grid-cols-2 lg:grid-cols-3 gap-2.5 pt-1">
                {labs.map((l: any) => {
                  const isSel = selectedLabId === l.lab_id
                  return (
                    <div
                      key={l.lab_id}
                      onClick={() => setSelectedLabId(l.lab_id)}
                      className={cn(
                        'cursor-pointer rounded-lg border p-3 transition-all',
                        isSel
                          ? 'border-indigo-500 bg-indigo-500/10 shadow-sm'
                          : 'border-border/60 bg-muted/20 hover:border-border hover:bg-muted/40'
                      )}
                    >
                      <div className="flex items-center justify-between gap-2">
                        <span className="font-semibold text-xs text-foreground">{l.title}</span>
                        <Badge variant="outline" className="text-[10px] border-indigo-400/40 text-indigo-400">
                          {l.max_score} ball
                        </Badge>
                      </div>
                      <p className="mt-1 line-clamp-2 text-[11px] text-muted-foreground">{l.description}</p>
                      <div className="mt-2 flex items-center justify-between text-[10.5px] text-muted-foreground">
                        <span>O'tish: <strong className="text-foreground">{l.passing_threshold_pct}%</strong></span>
                        <span>{l.items_count} ta mezon</span>
                      </div>
                    </div>
                  )
                })}
              </div>
            </Card>

            {/* Grading Report */}
            {gradeReport ? (
              <div className="space-y-4">
                {/* Score Summary Banner */}
                <div
                  className={cn(
                    'rounded-xl border p-4 flex flex-wrap items-center justify-between gap-4 shadow-sm',
                    gradeReport.passed
                      ? 'border-emerald-500/40 bg-emerald-500/10'
                      : 'border-rose-500/40 bg-rose-500/10'
                  )}
                >
                  <div className="flex items-center gap-3.5">
                    <div
                      className={cn(
                        'flex h-12 w-12 items-center justify-center rounded-xl text-xl font-black shadow-inner',
                        gradeReport.passed ? 'bg-emerald-500 text-white' : 'bg-rose-500 text-white'
                      )}
                    >
                      {gradeReport.grade_letter || (gradeReport.passed ? 'A' : 'F')}
                    </div>
                    <div>
                      <div className="flex items-center gap-2">
                        <span className="text-base font-bold text-foreground">
                          To'plangan Ball: {gradeReport.total_score ?? gradeReport.percentage} / {gradeReport.max_score || 100} ({gradeReport.percentage}%)
                        </span>
                        <Badge className={gradeReport.passed ? 'bg-emerald-600 text-white' : 'bg-rose-600 text-white'}>
                          {gradeReport.passed ? "MUVAFFAQIYATLI O'TDI" : 'QAYTA TOPSHIRISH KERAK'}
                        </Badge>
                      </div>
                      <p className="mt-1 text-xs text-muted-foreground">
                        {gradeReport.summary_feedback ||
                          (gradeReport.passed
                            ? "Barcha asosiy mezonlar to'liq bajarildi."
                            : "Talab qilingan ko'rsatkichlarga to'liq erishilmadi.")}
                      </p>
                    </div>
                  </div>

                  <div className="flex items-center gap-4 text-xs font-mono">
                    <div className="text-right">
                      <div className="text-muted-foreground text-[10.5px]">O'tgan mezonlar</div>
                      <div className="font-bold text-emerald-400">
                        {gradeReport.passed_checks_count ??
                          gradeReport.checklist?.filter((c: any) => c.status === 'PASS').length ??
                          0} ta
                      </div>
                    </div>
                    <div className="text-right">
                      <div className="text-muted-foreground text-[10.5px]">Xatolar</div>
                      <div className="font-bold text-rose-400">
                        {gradeReport.failed_checks_count ??
                          gradeReport.checklist?.filter((c: any) => c.status !== 'PASS').length ??
                          0} ta
                      </div>
                    </div>
                  </div>
                </div>

                {/* Rubric Checklist Table */}
                <Card className="border-border bg-card/60 p-4 space-y-3">
                  <div className="flex items-center justify-between border-b pb-2">
                    <span className="text-xs font-bold uppercase tracking-wider text-muted-foreground">
                      Batafsil Baholash Mezonlari (Rubrics Breakdown)
                    </span>
                    <span className="text-xs font-mono text-muted-foreground">
                      Lab ID: <strong className="text-primary">{gradeReport.lab_id}</strong>
                    </span>
                  </div>

                  <div className="divide-y divide-border/20">
                    {(gradeReport.checklist || gradeReport.check_results || []).map((c: any, idx: number) => {
                      const isPass = c.status === 'PASS' || c.passed === true
                      const isPartial = c.status === 'PARTIAL'
                      return (
                        <div key={idx} className="py-2.5 flex items-start justify-between gap-3">
                          <div className="flex items-start gap-2.5">
                            {isPass ? (
                              <CheckCircle2 className="h-4 w-4 text-emerald-400 shrink-0 mt-0.5" />
                            ) : isPartial ? (
                              <AlertTriangle className="h-4 w-4 text-amber-400 shrink-0 mt-0.5" />
                            ) : (
                              <XCircle className="h-4 w-4 text-rose-400 shrink-0 mt-0.5" />
                            )}
                            <div>
                              <div className="text-xs font-semibold text-foreground">{c.item || c.name}</div>
                              <p className="mt-0.5 text-[11px] text-muted-foreground">
                                {c.feedback || c.remediation_hint}
                              </p>
                            </div>
                          </div>
                          <div className="text-right shrink-0 font-mono text-xs">
                            <span
                              className={cn(
                                'font-bold',
                                isPass ? 'text-emerald-400' : isPartial ? 'text-amber-400' : 'text-rose-400'
                              )}
                            >
                              {c.awarded_points ?? c.points_awarded ?? 0}
                            </span>
                            <span className="text-muted-foreground"> / {c.max_points} ball</span>
                          </div>
                        </div>
                      )
                    })}
                  </div>
                </Card>
              </div>
            ) : (
              <Card className="border-dashed border-border/80 bg-muted/10 p-8 text-center text-muted-foreground">
                <GraduationCap className="mx-auto h-8 w-8 text-muted-foreground/60 mb-2" />
                <p className="text-xs">
                  Laboratoriya topshirig'ini tekshirish uchun yuqoridagi "Namunani Baholash" yoki "Joriy Topologiyani Baholash" tugmasini bosing.
                </p>
              </Card>
            )}
          </div>
        )}
      </div>
    </div>
  )

  if (!win) {
    return (
      <div className="glass flex h-full min-h-0 flex-1 flex-col overflow-hidden rounded-xl shadow-lg">
        <div className="flex items-center gap-2.5 border-b border-border/50 px-4 py-2.5 bg-card/25 shrink-0">
          <Cpu className="h-5 w-5 text-indigo-400" />
          <div>
            <div className="text-xs font-semibold text-foreground">Network Digital Twin Studio</div>
            <div className="text-[10.5px] text-muted-foreground">What-If Ssenariy Solveri, N-1 SPOF Bashorati va Bufferbloat Analizi</div>
          </div>
        </div>
        {bodyContent}
      </div>
    )
  }

  return (
    <WindowFrame
      win={win}
      icon={<Cpu className="h-5 w-5 text-indigo-400" />}
      title="Network Digital Twin Studio"
      sub="What-If Ssenariy Solveri, N-1 SPOF Bashorati va Bufferbloat Analizi"
    >
      {bodyContent}
    </WindowFrame>
  )
}
