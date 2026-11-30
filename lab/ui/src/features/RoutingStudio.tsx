import { useEffect, useState } from 'react'
import {
  Activity,
  CheckCircle2,
  ChevronRight,
  Cpu,
  Globe,
  Layers,
  Network,
  Play,
  RefreshCw,
  Search,
  ShieldAlert,
  Zap,
} from 'lucide-react'
import { Button } from '@/components/ui/button'
import { Badge } from '@/components/ui/badge'
import { toast } from '@/components/ui/toast'
import { api, formatApiError } from '@/lib/api'
import { cn } from '@/lib/utils'

export function RoutingStudio() {
  const [activeSubTab, setActiveSubTab] = useState<'sr' | 'bgp'>('sr')

  return (
    <div className="flex h-full w-full flex-col bg-background text-foreground">
      {/* Studio Topbar */}
      <div className="flex items-center justify-between border-b px-4 py-2.5">
        <div className="flex items-center gap-3">
          <div className="flex h-8 w-8 items-center justify-center rounded-lg bg-indigo-500/10 text-indigo-500">
            <Network className="h-4 w-4" />
          </div>
          <div>
            <h1 className="text-sm font-semibold tracking-tight">Advanced Routing & Telemetry Studio</h1>
            <p className="text-[11px] text-muted-foreground">
              Segment Routing (SRv6/SR-MPLS) · TI-LFA Sub-50ms FRR · BGP Looking Glass · RFC 4271 Decision Engine
            </p>
          </div>
        </div>

        {/* Tab Switcher */}
        <div className="flex items-center rounded-lg border bg-muted/40 p-0.5">
          <button
            onClick={() => setActiveSubTab('sr')}
            className={cn(
              'flex items-center gap-2 rounded-md px-3 py-1 text-xs font-medium transition-all',
              activeSubTab === 'sr'
                ? 'bg-background text-foreground shadow-sm font-semibold'
                : 'text-muted-foreground hover:text-foreground'
            )}
          >
            <Zap className="h-3.5 w-3.5 text-amber-500" />
            <span>Segment Routing & TI-LFA</span>
          </button>
          <button
            onClick={() => setActiveSubTab('bgp')}
            className={cn(
              'flex items-center gap-2 rounded-md px-3 py-1 text-xs font-medium transition-all',
              activeSubTab === 'bgp'
                ? 'bg-background text-foreground shadow-sm font-semibold'
                : 'text-muted-foreground hover:text-foreground'
            )}
          >
            <Globe className="h-3.5 w-3.5 text-cyan-500" />
            <span>BGP Looking Glass</span>
          </button>
        </div>
      </div>

      {/* Main Content Area */}
      <div className="flex-1 overflow-auto p-4">
        {activeSubTab === 'sr' ? <SegmentRoutingView /> : <BGPLookingGlassView />}
      </div>
    </div>
  )
}

// ═══════════════════════════════════════════════════════════════════════════
// 1. Segment Routing (SRv6 & SR-MPLS) View
// ═══════════════════════════════════════════════════════════════════════════

function SegmentRoutingView() {
  const [topology, setTopology] = useState<any>(null)
  const [loading, setLoading] = useState(false)
  const [srcNode, setSrcNode] = useState('R1')
  const [dstNode, setDstNode] = useState('R4')
  const [tilfaResult, setTilfaResult] = useState<any>(null)
  const [simMode, setSimMode] = useState<'mpls' | 'srv6'>('mpls')
  const [simTrace, setSimTrace] = useState<any>(null)
  const [failedLinkActive, setFailedLinkActive] = useState(false)

  const loadTopology = async () => {
    setLoading(true)
    try {
      const res = await api.get<any>('/api/routing/sr/topology')
      if (res) {
        setTopology(res)
        if (res.nodes && Object.keys(res.nodes).length >= 2) {
          const keys = Object.keys(res.nodes)
          setSrcNode(keys[0])
          setDstNode(keys[keys.length - 1])
        }
      }
    } catch (e: unknown) {
      toast(`Xato: ${formatApiError(e)}`, 'error')
    } finally {
      setLoading(false)
    }
  }

  useEffect(() => {
    loadTopology()
  }, [])

  const runTILFACalculation = async () => {
    try {
      const body: any = { src: srcNode, dst: dstNode }
      if (failedLinkActive) {
        body.failed_link = [srcNode, 'R2']
      }
      const res = await api.post<any>('/api/routing/sr/tilfa', body)
      if (res && res.ok) {
        setTilfaResult(res)
        toast('TI-LFA sub-50ms zaxira yo\'li muvaffaqiyatli hisoblandi', 'ok')
      }
    } catch (e: unknown) {
      toast(`TI-LFA xatosi: ${formatApiError(e)}`, 'error')
    }
  }

  const runForwardingSimulation = async () => {
    try {
      const body: any = { src: srcNode, dst: dstNode, mode: simMode }
      if (failedLinkActive) {
        body.failed_link = [srcNode, 'R2']
      }
      const res = await api.post<any>('/api/routing/sr/simulate', body)
      if (res && res.ok) {
        setSimTrace(res.trace)
        toast(`${simMode.toUpperCase()} simulyatsiyasi muvaffaqiyatli o'tkazildi`, 'ok')
      }
    } catch (e: unknown) {
      toast(`Simulyatsiya xatosi: ${formatApiError(e)}`, 'error')
    }
  }

  const nodesList = topology?.nodes ? Object.values(topology.nodes) : []

  return (
    <div className="flex flex-col gap-5">
      {/* Overview Cards */}
      <div className="grid grid-cols-1 md:grid-cols-4 gap-4">
        <div className="rounded-xl border bg-card/60 p-4 shadow-sm">
          <div className="flex items-center justify-between text-muted-foreground text-xs">
            <span>SRGB Global Label Block</span>
            <Layers className="h-4 w-4 text-indigo-400" />
          </div>
          <div className="mt-2 text-2xl font-bold font-mono">
            {topology?.srgb ? `${topology.srgb.start_label} – ${topology.srgb.end_label}` : '16000 – 23999'}
          </div>
          <p className="mt-1 text-[11px] text-muted-foreground">Sig'imi: 8000 global segment identifikatori</p>
        </div>

        <div className="rounded-xl border bg-card/60 p-4 shadow-sm">
          <div className="flex items-center justify-between text-muted-foreground text-xs">
            <span>SRv6 IPv6 Locator</span>
            <Globe className="h-4 w-4 text-cyan-400" />
          </div>
          <div className="mt-2 text-xl font-bold font-mono truncate">fc00:0:0::/48</div>
          <p className="mt-1 text-[11px] text-muted-foreground">Standard RFC 8986 Endpoint Behaviors</p>
        </div>

        <div className="rounded-xl border bg-card/60 p-4 shadow-sm">
          <div className="flex items-center justify-between text-muted-foreground text-xs">
            <span>TI-LFA Himoyasi</span>
            <CheckCircle2 className="h-4 w-4 text-emerald-400" />
          </div>
          <div className="mt-2 text-2xl font-bold text-emerald-500 font-mono">100% Qamrov</div>
          <p className="mt-1 text-[11px] text-muted-foreground">Topology-Independent Sub-50ms Failover</p>
        </div>

        <div className="rounded-xl border bg-card/60 p-4 shadow-sm">
          <div className="flex items-center justify-between text-muted-foreground text-xs">
            <span>Faol Router Tugunlari</span>
            <Cpu className="h-4 w-4 text-purple-400" />
          </div>
          <div className="mt-2 text-2xl font-bold font-mono">{nodesList.length} ta Tugun</div>
          <p className="mt-1 text-[11px] text-muted-foreground">Prefix-SID va Adjacency-SID bilan jihozlangan</p>
        </div>
      </div>

      {/* Two Column Section: SID Table & TI-LFA Calculator */}
      <div className="grid grid-cols-1 lg:grid-cols-2 gap-5">
        {/* SID Allocation Table */}
        <div className="rounded-xl border bg-card/60 p-4 shadow-sm flex flex-col">
          <div className="flex items-center justify-between border-b pb-3 mb-3">
            <div className="flex items-center gap-2">
              <Layers className="h-4 w-4 text-indigo-400" />
              <h2 className="text-xs font-semibold uppercase tracking-wider text-muted-foreground">
                Tugunlar va Segment Identifikatorlari (SIDs)
              </h2>
            </div>
            <Button size="xs" variant="outline" onClick={loadTopology} disabled={loading}>
              <RefreshCw className={cn('h-3.5 w-3.5 mr-1', loading && 'animate-spin')} />
              Yangilash
            </Button>
          </div>

          <div className="overflow-x-auto flex-1 max-h-72">
            <table className="w-full text-xs">
              <thead>
                <tr className="border-b text-left text-muted-foreground font-medium">
                  <th className="pb-2">Router</th>
                  <th className="pb-2">Loopback IPv4</th>
                  <th className="pb-2">Prefix-SID</th>
                  <th className="pb-2">SRv6 Locator</th>
                  <th className="pb-2">SRv6 End SID</th>
                </tr>
              </thead>
              <tbody className="divide-y">
                {nodesList.map((node: any) => (
                  <tr key={node.node_id} className="hover:bg-muted/30">
                    <td className="py-2 font-semibold font-mono">{node.node_id}</td>
                    <td className="py-2 font-mono text-muted-foreground">{node.loopback_ipv4 || '—'}</td>
                    <td className="py-2 font-mono font-bold text-indigo-400">{node.prefix_sid?.label || '1600' + node.node_id.replace(/\D/g, '')}</td>
                    <td className="py-2 font-mono text-muted-foreground">{node.srv6_locator || 'fc00:0:' + node.node_id.replace(/\D/g, '') + '::/48'}</td>
                    <td className="py-2 font-mono text-cyan-400">{node.srv6_locator ? node.srv6_locator.replace('/48', '1') : '—'}</td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
        </div>

        {/* TI-LFA Fast Reroute Calculator Card */}
        <div className="rounded-xl border bg-card/60 p-4 shadow-sm flex flex-col">
          <div className="flex items-center justify-between border-b pb-3 mb-3">
            <div className="flex items-center gap-2">
              <Zap className="h-4 w-4 text-amber-400" />
              <h2 className="text-xs font-semibold uppercase tracking-wider text-muted-foreground">
                TI-LFA Sub-50ms Fast Reroute Kalkulyatori
              </h2>
            </div>
            <Badge variant="outline" className="text-[10px] text-emerald-400 border-emerald-500/30">
              RFC 7490 / 7916
            </Badge>
          </div>

          {/* Form */}
          <div className="flex flex-wrap items-center gap-3 mb-4">
            <div className="flex items-center gap-2">
              <span className="text-xs text-muted-foreground">Manba:</span>
              <select
                className="h-8 rounded-md border bg-background px-2 text-xs font-mono"
                value={srcNode}
                onChange={(e) => setSrcNode(e.target.value)}
              >
                {nodesList.map((n: any) => (
                  <option key={n.node_id} value={n.node_id}>
                    {n.node_id}
                  </option>
                ))}
              </select>
            </div>

            <div className="flex items-center gap-2">
              <span className="text-xs text-muted-foreground">Manzil:</span>
              <select
                className="h-8 rounded-md border bg-background px-2 text-xs font-mono"
                value={dstNode}
                onChange={(e) => setDstNode(e.target.value)}
              >
                {nodesList.map((n: any) => (
                  <option key={n.node_id} value={n.node_id}>
                    {n.node_id}
                  </option>
                ))}
              </select>
            </div>

            <label className="flex items-center gap-1.5 text-xs cursor-pointer select-none">
              <input
                type="checkbox"
                className="rounded border"
                checked={failedLinkActive}
                onChange={(e) => setFailedLinkActive(e.target.checked)}
              />
              <span className="text-rose-400 font-medium">Link Buzilishini Simulyatsiya Qilish</span>
            </label>

            <Button size="xs" onClick={runTILFACalculation} className="ml-auto font-medium">
              <Play className="h-3.5 w-3.5 mr-1" />
              TI-LFA Hisoblash
            </Button>
          </div>

          {/* TI-LFA Results Box */}
          {tilfaResult ? (
            <div className="rounded-lg border bg-background/50 p-3 text-xs flex flex-col gap-2.5">
              <div className="flex items-center justify-between border-b pb-2">
                <span className="font-semibold text-foreground">Asosiy SPF Yo'li:</span>
                <span className="font-mono text-indigo-400 font-bold">
                  {tilfaResult.primary_path?.join(' ➔ ')} (Metrika: {tilfaResult.primary_cost})
                </span>
              </div>

              {tilfaResult.failed_link && (
                <div className="flex items-center justify-between text-muted-foreground">
                  <span>Buzilgan Kabel (Himoyalangan):</span>
                  <span className="font-mono text-rose-400 font-semibold">
                    {tilfaResult.failed_link[0]} ⇥ {tilfaResult.failed_link[1]}
                  </span>
                </div>
              )}

              <div className="grid grid-cols-2 gap-2 my-1">
                <div className="rounded-md border p-2 bg-card/40">
                  <span className="text-[10px] text-muted-foreground font-semibold uppercase">P-Space (S-E siz yetish mumkin):</span>
                  <div className="font-mono mt-1 text-emerald-400">
                    {tilfaResult.p_space?.length ? tilfaResult.p_space.join(', ') : 'Bo\'sh'}
                  </div>
                </div>

                <div className="rounded-md border p-2 bg-card/40">
                  <span className="text-[10px] text-muted-foreground font-semibold uppercase">Q-Space (D ga S-E siz boradi):</span>
                  <div className="font-mono mt-1 text-cyan-400">
                    {tilfaResult.q_space?.length ? tilfaResult.q_space.join(', ') : 'Bo\'sh'}
                  </div>
                </div>
              </div>

              <div className="flex items-center justify-between border-t pt-2">
                <span className="font-semibold">PQ-Tugun:</span>
                <span className="font-mono font-bold text-amber-400">
                  {tilfaResult.pq_node || tilfaResult.p_node || 'To\'g\'ridan-to\'g\'ri LFA'}
                </span>
              </div>

              <div className="flex items-center justify-between border-t pt-2">
                <span className="font-semibold">TI-LFA Zaxira SID Stak:</span>
                <span className="font-mono font-bold text-emerald-400">
                  {tilfaResult.repair_mpls_labels?.length
                    ? `[${tilfaResult.repair_mpls_labels.join(', ')}] (MPLS Label Stack)`
                    : 'Direct LFA (0 labels required)'}
                </span>
              </div>
            </div>
          ) : (
            <div className="flex flex-1 items-center justify-center rounded-lg border border-dashed p-6 text-muted-foreground text-xs">
              Manba va manzilni tanlab, "TI-LFA Hisoblash" tugmasini bosing
            </div>
          )}
        </div>
      </div>

      {/* Packet Forwarding Simulation Section */}
      <div className="rounded-xl border bg-card/60 p-4 shadow-sm flex flex-col">
        <div className="flex items-center justify-between border-b pb-3 mb-3">
          <div className="flex items-center gap-2">
            <Activity className="h-4 w-4 text-cyan-400" />
            <h2 className="text-xs font-semibold uppercase tracking-wider text-muted-foreground">
              Segment Routing Forwarding Trace Simulyatori (SR-MPLS / SRv6)
            </h2>
          </div>
          <div className="flex items-center gap-2">
            <div className="flex items-center rounded border bg-muted/40 p-0.5 text-xs">
              <button
                className={cn('px-2.5 py-0.5 rounded font-medium', simMode === 'mpls' && 'bg-background shadow-xs font-bold')}
                onClick={() => setSimMode('mpls')}
              >
                SR-MPLS
              </button>
              <button
                className={cn('px-2.5 py-0.5 rounded font-medium', simMode === 'srv6' && 'bg-background shadow-xs font-bold')}
                onClick={() => setSimMode('srv6')}
              >
                SRv6
              </button>
            </div>

            <Button size="xs" onClick={runForwardingSimulation}>
              <Play className="h-3.5 w-3.5 mr-1" />
              Paket Yo'lini Sinash
            </Button>
          </div>
        </div>

        {simTrace ? (
          <div className="flex flex-col gap-2">
            <div className="flex items-center justify-between text-xs font-semibold text-muted-foreground">
              <span>Harakat bosqichlari ({simTrace.hops?.length || 0} ta sakrash):</span>
              <span className="font-mono text-emerald-400">{simTrace.status || 'Yetib bordi'}</span>
            </div>

            <div className="flex flex-wrap items-center gap-2 pt-2">
              {simTrace.hops?.map((hop: any, idx: number) => (
                <div key={idx} className="flex items-center gap-2">
                  <div className="rounded-lg border bg-background/80 p-2.5 text-xs shadow-xs min-w-[140px]">
                    <div className="flex items-center justify-between font-mono font-bold text-foreground">
                      <span>{hop.node || hop.router}</span>
                      <Badge variant="outline" className="text-[9px]">
                        Hop #{idx + 1}
                      </Badge>
                    </div>
                    <div className="mt-1 text-[11px] text-muted-foreground">
                      Amal: <span className="font-semibold text-indigo-400">{hop.operation || hop.action || 'FORWARD'}</span>
                    </div>
                    {hop.label_stack && (
                      <div className="mt-1 font-mono text-[10.5px] text-emerald-400">
                        Labels: [{hop.label_stack.join(', ')}]
                      </div>
                    )}
                    {hop.segments_left !== undefined && (
                      <div className="mt-1 font-mono text-[10.5px] text-cyan-400">
                        Segments Left: {hop.segments_left}
                      </div>
                    )}
                  </div>
                  {idx < (simTrace.hops.length - 1) && <ChevronRight className="h-4 w-4 text-muted-foreground" />}
                </div>
              ))}
            </div>
          </div>
        ) : (
          <div className="py-6 text-center text-xs text-muted-foreground">
            Paket marshrutini va leybllar o'zgarishini ko'rish uchun "Paket Yo'lini Sinash" tugmasini bosing
          </div>
        )}
      </div>
    </div>
  )
}

// ═══════════════════════════════════════════════════════════════════════════
// 2. BGP Looking Glass View
// ═══════════════════════════════════════════════════════════════════════════

function BGPLookingGlassView() {
  const [summary, setSummary] = useState<any>(null)
  const [cliOutput, setCliOutput] = useState<string>('')
  const [searchPrefix, setSearchPrefix] = useState<string>('8.8.8.0/24')
  const [routeDetail, setRouteDetail] = useState<any>(null)
  const [loading, setLoading] = useState(false)
  const [leaks, setLeaks] = useState<any>(null)

  const loadSummary = async () => {
    setLoading(true)
    try {
      const res = await api.get<any>('/api/routing/bgp/summary')
      if (res && res.ok) {
        setSummary(res)
        setCliOutput(res.cli_output)
      }
      const leaksRes = await api.get<any>('/api/routing/bgp/leaks')
      if (leaksRes && leaksRes.ok) {
        setLeaks(leaksRes)
      }
    } catch (e: unknown) {
      toast(`BGP yuklashda xato: ${formatApiError(e)}`, 'error')
    } finally {
      setLoading(false)
    }
  }

  const queryRoute = async (pfx: string) => {
    setLoading(true)
    try {
      const res = await api.get<any>(`/api/routing/bgp/route?prefix=${encodeURIComponent(pfx)}`)
      if (res && res.ok) {
        setRouteDetail(res)
        setCliOutput(res.cli_output)
      }
    } catch (e: unknown) {
      toast(`Marshrut topilmadi: ${formatApiError(e)}`, 'error')
    } finally {
      setLoading(false)
    }
  }

  const queryFullTable = async () => {
    setLoading(true)
    try {
      const res = await api.get<any>('/api/routing/bgp/table')
      if (res && res.ok) {
        setCliOutput(res.cli_output)
        setRouteDetail(null)
      }
    } catch (e: unknown) {
      toast(`Jadval yuklashda xato: ${formatApiError(e)}`, 'error')
    } finally {
      setLoading(false)
    }
  }

  useEffect(() => {
    loadSummary()
  }, [])

  return (
    <div className="flex flex-col gap-5">
      {/* Top Controls & Search Bar */}
      <div className="flex flex-wrap items-center justify-between gap-3 rounded-xl border bg-card/60 p-3 shadow-sm">
        <div className="flex flex-wrap items-center gap-2">
          <Button size="xs" variant="outline" onClick={loadSummary} disabled={loading}>
            show ip bgp summary
          </Button>
          <Button size="xs" variant="outline" onClick={queryFullTable} disabled={loading}>
            show ip bgp (full table)
          </Button>
        </div>

        {/* Prefix Search Box */}
        <div className="flex items-center gap-2">
          <div className="relative">
            <Search className="absolute left-2.5 top-2 h-3.5 w-3.5 text-muted-foreground" />
            <input
              type="text"
              placeholder="Masalan: 8.8.8.0/24 yoki 1.1.1.0/24"
              value={searchPrefix}
              onChange={(e) => setSearchPrefix(e.target.value)}
              className="h-8 w-60 rounded-md border bg-background pl-8 pr-3 text-xs font-mono"
            />
          </div>
          <Button size="xs" onClick={() => queryRoute(searchPrefix)} disabled={loading || !searchPrefix}>
            Qidirish
          </Button>
        </div>
      </div>

      {/* Security Anomalies Alert (Route Leaks & Hijacks) */}
      {leaks && leaks.total_anomalies > 0 && (
        <div className="rounded-xl border border-amber-500/30 bg-amber-500/10 p-3 text-xs flex items-center justify-between">
          <div className="flex items-center gap-2 text-amber-500 font-semibold">
            <ShieldAlert className="h-4 w-4" />
            <span>Xavfsizlik Ogohlantirishi: {leaks.total_anomalies} ta BGP Anomaliyasi Aniqlangan</span>
          </div>
          <div className="flex items-center gap-2 text-muted-foreground text-[11px]">
            <span>RFC 7908 Valley-Free Qoidabuzarliklari yoki RPKI Hijack xavfi</span>
          </div>
        </div>
      )}

      {/* Two Column Layout: Looking Glass Terminal & Decision Tree Inspector */}
      <div className="grid grid-cols-1 lg:grid-cols-2 gap-5">
        {/* Monospace Looking Glass Terminal Display */}
        <div className="rounded-xl border bg-card/60 p-4 shadow-sm flex flex-col">
          <div className="flex items-center justify-between border-b pb-2 mb-3 text-xs font-semibold text-muted-foreground">
            <span>Cisco / RouteViews Looking Glass Chiqishi:</span>
            <Badge variant="outline" className="font-mono text-[10px]">
              Local AS {summary?.local_as || 65000} · RID {summary?.router_id || '10.0.0.1'}
            </Badge>
          </div>
          <pre className="flex-1 min-h-[300px] max-h-[460px] overflow-auto rounded-lg bg-zinc-950 p-3.5 font-mono text-[12px] leading-relaxed text-zinc-100 shadow-inner">
            {cliOutput || 'Ma\'lumot kutilmoqda...'}
          </pre>
        </div>

        {/* RFC 4271 Best Path Decision Tree Inspector */}
        <div className="rounded-xl border bg-card/60 p-4 shadow-sm flex flex-col">
          <div className="flex items-center justify-between border-b pb-2 mb-3 text-xs font-semibold text-muted-foreground">
            <span>RFC 4271 Best Path Tanlash Tahlili:</span>
            <span className="text-[11px] text-indigo-400">9-bosqichli Tie-Breaker</span>
          </div>

          {routeDetail ? (
            <div className="flex flex-col gap-3 overflow-auto max-h-[460px]">
              <div className="text-xs text-muted-foreground">
                Prefiks: <span className="font-mono font-bold text-foreground">{routeDetail.prefix}</span> ({routeDetail.paths_available} ta marshrut mavjud)
              </div>

              {routeDetail.paths?.map((path: any, idx: number) => (
                <div
                  key={idx}
                  className={cn(
                    'rounded-lg border p-3 text-xs flex flex-col gap-1.5 transition-all',
                    path.is_best ? 'border-emerald-500/50 bg-emerald-500/5 shadow-xs' : 'bg-background/40'
                  )}
                >
                  <div className="flex items-center justify-between">
                    <div className="flex items-center gap-2">
                      <span className="font-bold">Yo'l #{idx + 1}</span>
                      {path.is_best ? (
                        <Badge variant="success" className="text-[10px]">
                          ★ Eng Maqbul (Best)
                        </Badge>
                      ) : (
                        <Badge variant="outline" className="text-[10px] text-muted-foreground">
                          Zaxira
                        </Badge>
                      )}
                    </div>
                    <span className="font-mono text-muted-foreground">{path.peer_ip}</span>
                  </div>

                  <div className="grid grid-cols-2 gap-2 text-[11px] mt-1 font-mono">
                    <div>
                      AS-Path:{' '}
                      <span className="font-bold text-foreground">
                        {path.attributes?.as_path?.join(' ') || 'Local'}
                      </span>
                    </div>
                    <div>
                      Next Hop: <span className="text-foreground">{path.attributes?.next_hop}</span>
                    </div>
                    <div>
                      Local Pref: <span className="text-foreground">{path.attributes?.local_pref}</span>
                    </div>
                    <div>
                      Weight: <span className="text-foreground">{path.attributes?.weight}</span>
                    </div>
                  </div>

                  {path.reason && (
                    <div className="mt-1 rounded bg-muted/50 p-2 text-[11.5px] border-l-2 border-indigo-500">
                      <span className="font-semibold text-foreground">Qaror Sababi: </span>
                      <span className="text-muted-foreground">{path.reason}</span>
                    </div>
                  )}
                </div>
              ))}
            </div>
          ) : (
            <div className="flex flex-1 items-center justify-center rounded-lg border border-dashed p-6 text-muted-foreground text-xs text-center">
              Yuqoridagi qidiruv panelidan prefiksni kiriting va "Qidirish" tugmasini bosing
            </div>
          )}
        </div>
      </div>
    </div>
  )
}
