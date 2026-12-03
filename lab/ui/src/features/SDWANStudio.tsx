import { useEffect, useState } from 'react'
import {
  ArrowDownUp,
  Clock,
  Flame,
  Globe,
  Layers,
  RefreshCw,
  Route,
  ShieldCheck,
  Sparkles,
  Zap,
} from 'lucide-react'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Card } from '@/components/ui/card'
import { Segmented } from '@/components/ui/tabs'
import { toast } from '@/components/ui/toast'
import { api, formatApiError } from '@/lib/api'
import { type Win } from '@/lib/store'
import { cn } from '@/lib/utils'
import { WindowFrame } from './WindowFrame'

export function SDWANStudio({ win }: { win?: Win }) {
  const [tab, setTab] = useState<'tunnels' | 'vxlan' | 'wireguard' | 'history'>('tunnels')
  const [loading, setLoading] = useState(false)

  // SD-WAN Tunnels State
  const [tunnelsData, setTunnelsData] = useState<any>(null)
  const [selectedApp, setSelectedApp] = useState<'voip' | 'video' | 'critical_data' | 'bulk_backup'>('voip')
  const [steerResult, setSteerResult] = useState<any>(null)
  const [impairLoss, setImpairLoss] = useState<number>(3.5)
  const [impairLatency, setImpairLatency] = useState<number>(50)
  const [targetTunnel, setTargetTunnel] = useState<string>('mpls_1')

  // VXLAN State
  const [vxlanData, setVxlanData] = useState<any>(null)
  const [encapResult, setEncapResult] = useState<any>(null)

  // WireGuard State
  const [wgData, setWgData] = useState<any>(null)
  const [hsResult, setHsResult] = useState<any>(null)

  const fetchTunnels = async () => {
    try {
      const res = await api.get<any>('/api/overlay/sdwan/tunnels')
      setTunnelsData(res)
    } catch {
      // Fallback if backend offline
    }
  }

  const fetchVxlan = async () => {
    try {
      const res = await api.get<any>('/api/overlay/vxlan/status')
      setVxlanData(res)
    } catch {
      /* */
    }
  }

  const fetchWg = async () => {
    try {
      const res = await api.get<any>('/api/overlay/wireguard/status')
      setWgData(res)
    } catch {
      /* */
    }
  }

  useEffect(() => {
    fetchTunnels()
    fetchVxlan()
    fetchWg()
  }, [])

  const handleSteer = async () => {
    setLoading(true)
    try {
      const res = await api.post<any>('/api/overlay/sdwan/steer', { app_class: selectedApp })
      setSteerResult(res)
      toast(`Yo'nalish aniqlandi: ${res.selected_tunnel?.name}`, 'ok')
    } catch (e: unknown) {
      toast(`Xatolik: ${formatApiError(e)}`, 'error')
    } finally {
      setLoading(false)
    }
  }

  const handleImpair = async () => {
    setLoading(true)
    try {
      const res = await api.post<any>('/api/overlay/sdwan/impair', {
        tunnel_id: targetTunnel,
        add_latency_ms: impairLatency,
        add_loss_pct: impairLoss,
      })
      toast(`Degradatsiya qo'shildi: ${res.failovers_triggered} ta avtomatik failover faollashdi`, 'ok')
      fetchTunnels()
    } catch (e: unknown) {
      toast(`Xatolik: ${formatApiError(e)}`, 'error')
    } finally {
      setLoading(false)
    }
  }

  const handleEncap = async () => {
    try {
      const res = await api.post<any>('/api/overlay/vxlan/encap', {
        vni: 10010,
        src_mac: '00:11:22:aa:bb:cc',
        dst_mac: '00:11:22:dd:ee:ff',
        src_vtep_ip: '198.51.100.1',
      })
      setEncapResult(res)
      toast("VXLAN enkapsulyatsiyasi hisoblandi (50B overhead)", 'ok')
    } catch (e: unknown) {
      toast(`Xatolik: ${formatApiError(e)}`, 'error')
    }
  }

  const handleHandshake = async () => {
    try {
      const res = await api.post<any>('/api/overlay/wireguard/handshake', {})
      setHsResult(res)
      toast("WireGuard Noise IK handshake muvaffaqiyatli o'rnatildi", 'ok')
      fetchWg()
    } catch (e: unknown) {
      toast(`Xatolik: ${formatApiError(e)}`, 'error')
    }
  }

  const tunnels = tunnelsData?.tunnels ? Object.values(tunnelsData.tunnels) : []
  const failovers = tunnelsData?.recent_failovers || []

  const bodyContent = (
    <div className="flex h-full min-h-0 flex-1 flex-col overflow-hidden bg-background/50">
      {/* Top Navbar */}
      <div className="flex flex-wrap items-center justify-between gap-2 border-b bg-card/40 px-3 py-2 shadow-sm">
        <Segmented
          value={tab}
          onChange={setTab}
          items={[
            { value: 'tunnels', label: 'SD-WAN Tunnellar & Dynamic SLA' },
            { value: 'vxlan', label: 'VXLAN EVPN Data-Plane' },
            { value: 'wireguard', label: 'WireGuard Kripto VPN & MTU' },
            { value: 'history', label: 'Failover Hodisalari Qaydnomasi' },
          ]}
        />

        <div className="flex items-center gap-2">
          <Badge variant="outline" className="text-cyan-400 border-cyan-500/30 font-mono text-[11px]">
            <Globe className="mr-1 h-3 w-3" /> Multi-Cloud Overlay
          </Badge>
          <Button size="xs" variant="ghost" onClick={() => { fetchTunnels(); fetchVxlan(); fetchWg(); }}>
            <RefreshCw className="h-3 w-3" />
          </Button>
        </div>
      </div>

      {/* Main Container */}
      <div className="min-h-0 flex-1 overflow-auto p-4 space-y-4">
        {/* TAB 1: SD-WAN TUNNELS & DYNAMIC SLA STEERING */}
        {tab === 'tunnels' && (
          <div className="space-y-4">
            {/* Tunnels Overview Cards */}
            <div className="grid grid-cols-1 gap-3 md:grid-cols-3">
              {tunnels.map((t: any) => {
                const isHealthy = t.status === 'healthy'
                return (
                  <Card
                    key={t.tunnel_id}
                    className={cn(
                      "p-3.5 border transition-all",
                      isHealthy ? "border-emerald-500/30 bg-card/60" : "border-red-500/40 bg-red-950/15"
                    )}
                  >
                    <div className="flex items-center justify-between border-b pb-2">
                      <div className="flex items-center gap-2">
                        <span className={cn(
                          "h-2.5 w-2.5 rounded-full",
                          isHealthy ? "bg-emerald-400 animate-pulse" : "bg-red-400"
                        )} />
                        <span className="font-bold text-sm text-foreground">{t.name}</span>
                      </div>
                      <Badge variant={isHealthy ? "outline" : "destructive"} className="text-[10px] uppercase font-mono">
                        {t.status}
                      </Badge>
                    </div>

                    <div className="mt-3 grid grid-cols-2 gap-2 text-xs font-mono">
                      <div className="rounded bg-muted/40 p-1.5">
                        <div className="text-[10px] text-muted-foreground">Kechikish (RTT)</div>
                        <div className="font-bold text-foreground">{t.latency_ms} ms</div>
                      </div>
                      <div className="rounded bg-muted/40 p-1.5">
                        <div className="text-[10px] text-muted-foreground">Jitter</div>
                        <div className="font-bold text-foreground">{t.jitter_ms} ms</div>
                      </div>
                      <div className="rounded bg-muted/40 p-1.5">
                        <div className="text-[10px] text-muted-foreground">Paket Yo'qotish</div>
                        <div className={cn("font-bold", t.packet_loss_pct > 1.0 ? "text-red-400" : "text-emerald-400")}>
                          {t.packet_loss_pct}%
                        </div>
                      </div>
                      <div className="rounded bg-muted/40 p-1.5">
                        <div className="text-[10px] text-muted-foreground">O'tkazuvchanlik</div>
                        <div className="font-bold text-foreground">{t.bandwidth_mbps} Mbps</div>
                      </div>
                    </div>

                    <div className="mt-2.5 flex items-center justify-between text-[11px] text-muted-foreground border-t pt-2">
                      <span>Media: <b className="text-foreground uppercase">{t.media_type}</b></span>
                      <span>Narx: <b className="text-foreground">${t.cost_per_gb}/GB</b></span>
                    </div>
                  </Card>
                )
              })}
            </div>

            {/* Application-Aware Path Steering & Impairment Simulator */}
            <div className="grid grid-cols-1 gap-4 lg:grid-cols-2">
              {/* Box 1: Steering Tester */}
              <Card className="border-border bg-card/60 p-4 space-y-3">
                <div className="flex items-center gap-2 font-bold text-sm text-foreground">
                  <Route className="h-4 w-4 text-primary" /> Application-Aware Yo'l Tanlash Sinovi
                </div>
                <div className="text-xs text-muted-foreground">
                  Ilova trafigi turini tanlang. SD-WAN router har bir tunnelning real-vaqt parametrlarini tekshirib, eng maqbul yo'lga yo'naltiradi.
                </div>

                <div className="flex flex-wrap items-center gap-2">
                  <select
                    value={selectedApp}
                    onChange={(e: any) => setSelectedApp(e.target.value)}
                    className="h-8 rounded border border-border bg-card px-2.5 text-xs font-mono text-foreground"
                  >
                    <option value="voip">VoIP Ovozli Aloqa (Max Latency 80ms, Loss &lt; 0.5%)</option>
                    <option value="video">Video Konferensiya (Max Latency 120ms, Loss &lt; 1%)</option>
                    <option value="critical_data">Kritik ERP Ma'lumotlari (Loss &lt; 0.1%)</option>
                    <option value="bulk_backup">Katta Hajmli Backup (Arzon narx &gt; 20Mbps)</option>
                  </select>
                  <Button size="xs" onClick={handleSteer} disabled={loading}>
                    <Sparkles className="mr-1 h-3 w-3" /> Yo'nalishni Aniqlash
                  </Button>
                </div>

                {steerResult && (
                  <div className="rounded-lg border border-primary/30 bg-primary/10 p-3 space-y-1.5 text-xs font-mono">
                    <div className="flex items-center justify-between">
                      <span className="text-muted-foreground">Tanlangan Optimal Tunnel:</span>
                      <span className="font-bold text-primary">{steerResult.selected_tunnel?.name}</span>
                    </div>
                    <div className="flex items-center justify-between">
                      <span className="text-muted-foreground">SLA Holati:</span>
                      <span className={steerResult.sla_met ? "text-emerald-400 font-bold" : "text-red-400 font-bold"}>
                        {steerResult.sla_met ? "✓ Barcha SLA Talablari Qoniqtirildi" : "⚠ Fallback (Barcha Tunnellar Buzilgan)"}
                      </span>
                    </div>
                    <div className="text-[11px] text-muted-foreground mt-1">
                      Strategiya: <span className="text-foreground">{steerResult.strategy}</span>
                    </div>
                  </div>
                )}
              </Card>

              {/* Box 2: Impairment & Dynamic Failover */}
              <Card className="border-border bg-card/60 p-4 space-y-3">
                <div className="flex items-center gap-2 font-bold text-sm text-foreground">
                  <Flame className="h-4 w-4 text-red-400" /> Kanal Degradatsiyasi va Sub-Soniyali Failover
                </div>
                <div className="text-xs text-muted-foreground">
                  Tanlangan tunnelga sun'iy paket yo'qotish yoki kechikish inyeksiya qilib, SD-WAN routerining boshqa kanalga avtomatik ko'chishini (Failover) sinang.
                </div>

                <div className="grid grid-cols-2 gap-2 text-xs">
                  <div>
                    <span className="text-muted-foreground text-[11px]">Tunnel:</span>
                    <select
                      value={targetTunnel}
                      onChange={(e) => setTargetTunnel(e.target.value)}
                      className="mt-1 h-7 w-full rounded border border-border bg-card px-2 font-mono"
                    >
                      <option value="mpls_1">MPLS Dedicated Trunk</option>
                      <option value="inet_wg">Business Internet (WireGuard)</option>
                      <option value="lte_backup">Cellular 5G Backup Link</option>
                    </select>
                  </div>
                  <div>
                    <span className="text-muted-foreground text-[11px]">Qo'shimcha Yo'qotish (%):</span>
                    <input
                      type="number"
                      step="0.5"
                      value={impairLoss}
                      onChange={(e) => setImpairLoss(parseFloat(e.target.value) || 0)}
                      className="mt-1 h-7 w-full rounded border border-border bg-card px-2 font-mono"
                    />
                  </div>
                  <div>
                    <span className="text-muted-foreground text-[11px]">Qo'shimcha Kechikish (ms):</span>
                    <input
                      type="number"
                      step="5"
                      value={impairLatency}
                      onChange={(e) => setImpairLatency(parseFloat(e.target.value) || 0)}
                      className="mt-1 h-7 w-full rounded border border-border bg-card px-2 font-mono"
                    />
                  </div>
                </div>

                <Button size="xs" variant="destructive" onClick={handleImpair} disabled={loading} className="w-full">
                  <Zap className="mr-1 h-3 w-3" /> Degradatsiya Kiritish & Failoverni Ishga Tushirish
                </Button>
              </Card>
            </div>
          </div>
        )}

        {/* TAB 2: VXLAN EVPN DATA-PLANE */}
        {tab === 'vxlan' && (
          <div className="space-y-4">
            <div className="grid grid-cols-1 gap-3 md:grid-cols-3">
              <Card className="p-3 border-cyan-500/20 bg-cyan-950/20">
                <div className="text-[11px] text-muted-foreground">Jami VTEP Tugunlar</div>
                <div className="mt-1 font-mono text-xl font-bold text-cyan-300">
                  {vxlanData?.total_vteps ?? 2} <span className="text-xs font-normal">endpoint</span>
                </div>
              </Card>
              <Card className="p-3 border-border bg-card/40">
                <div className="text-[11px] text-muted-foreground">BGP EVPN Type-2 MAC Marshrutlar</div>
                <div className="mt-1 font-mono text-xl font-bold text-foreground">
                  {vxlanData?.total_evpn_type2_routes ?? 1} <span className="text-xs font-normal">route</span>
                </div>
              </Card>
              <Card className="p-3 border-border bg-card/40">
                <div className="text-[11px] text-muted-foreground">Standart IANA VXLAN Porti</div>
                <div className="mt-1 font-mono text-xl font-bold text-foreground">
                  UDP 4789
                </div>
              </Card>
            </div>

            <Card className="border-border bg-card/60 p-4 space-y-3">
              <div className="flex items-center justify-between">
                <div className="font-bold text-sm text-foreground flex items-center gap-2">
                  <Layers className="h-4 w-4 text-cyan-400" /> RFC 7348 VXLAN Enkapsulyatsiya Sinovi
                </div>
                <Button size="xs" onClick={handleEncap}>
                  <ArrowDownUp className="mr-1 h-3 w-3" /> Paketni Enkapsulyatsiya Qilish
                </Button>
              </div>

              {encapResult && (
                <div className="rounded-lg border border-cyan-500/30 bg-cyan-950/30 p-3 space-y-2 font-mono text-xs">
                  <div className="flex justify-between border-b border-border/40 pb-1.5">
                    <span className="text-muted-foreground">Rejim:</span>
                    <span className="text-cyan-300 font-bold">{encapResult.mode} (VNI {encapResult.vni})</span>
                  </div>
                  <div className="grid grid-cols-2 gap-2 text-[11px]">
                    <div>
                      <span className="text-muted-foreground">Tashqi IP (Underlay):</span>
                      <div className="text-foreground">{encapResult.outer_encapsulation?.outer_src_ip} ➔ {encapResult.outer_encapsulation?.outer_dst_ip}</div>
                    </div>
                    <div>
                      <span className="text-muted-foreground">Ichki Ethernet (Overlay):</span>
                      <div className="text-foreground">{encapResult.inner_frame?.src_mac} ➔ {encapResult.inner_frame?.dst_mac}</div>
                    </div>
                  </div>
                  <div className="text-[10px] text-muted-foreground pt-1 border-t border-border/40">
                    Sarlavha Hex: <span className="text-foreground">{encapResult.outer_encapsulation?.vxlan_header_hex}</span> | Qo'shimcha Yuk: <b>50 bayt</b>
                  </div>
                </div>
              )}
            </Card>
          </div>
        )}

        {/* TAB 3: WIREGUARD CRYPTO VPN */}
        {tab === 'wireguard' && (
          <div className="space-y-4">
            <div className="grid grid-cols-1 gap-3 md:grid-cols-3">
              <Card className="p-3 border-emerald-500/20 bg-emerald-950/20">
                <div className="text-[11px] text-muted-foreground">Interfeys va Port</div>
                <div className="mt-1 font-mono text-lg font-bold text-emerald-300">
                  {wgData?.interface || 'wg0'} : {wgData?.listen_port || 51820}
                </div>
              </Card>
              <Card className="p-3 border-border bg-card/40">
                <div className="text-[11px] text-muted-foreground">Tavsiya Qilingan MTU</div>
                <div className="mt-1 font-mono text-lg font-bold text-foreground">
                  1420 bayt (MSS: 1400B)
                </div>
              </Card>
              <Card className="p-3 border-border bg-card/40">
                <div className="text-[11px] text-muted-foreground">Kriptografik Protokol</div>
                <div className="mt-1 font-mono text-xs font-bold text-foreground">
                  Noise IK (ChaCha20-Poly1305)
                </div>
              </Card>
            </div>

            <Card className="border-border bg-card/60 p-4 space-y-3">
              <div className="flex items-center justify-between">
                <div className="font-bold text-sm text-foreground flex items-center gap-2">
                  <ShieldCheck className="h-4 w-4 text-emerald-400" /> WireGuard Peerlar va Cryptokey Routing
                </div>
                <Button size="xs" onClick={handleHandshake}>
                  <Zap className="mr-1 h-3 w-3 text-emerald-400" /> Noise IK Handshake Boshlash
                </Button>
              </div>

              {hsResult && (
                <div className="rounded-lg border border-emerald-500/30 bg-emerald-950/20 p-3 font-mono text-xs space-y-1">
                  <div className="flex justify-between text-emerald-400 font-bold">
                    <span>Handshake Holati: O'rnatildi (ESTABLISHED)</span>
                    <span>RTT: {hsResult.handshake_rtt_ms} ms</span>
                  </div>
                  <div className="text-[11px] text-muted-foreground">
                    Protokol: {hsResult.protocol}
                  </div>
                </div>
              )}

              <div className="overflow-x-auto">
                <table className="w-full text-left font-mono text-xs">
                  <thead className="border-b border-border/50 text-muted-foreground text-[11px]">
                    <tr>
                      <th className="py-1.5">Peer Ochiq Kaliti</th>
                      <th>Endpoint (IP:Port)</th>
                      <th>AllowedIPs</th>
                      <th>Holat</th>
                    </tr>
                  </thead>
                  <tbody className="divide-y divide-border/20">
                    {(wgData?.peers || []).map((p: any, idx: number) => (
                      <tr key={idx} className="hover:bg-muted/30">
                        <td className="py-2 text-foreground font-bold">{p.public_key?.slice(0, 24)}...</td>
                        <td className="text-muted-foreground">{p.endpoint}</td>
                        <td className="text-foreground">{p.allowed_ips?.join(', ')}</td>
                        <td>
                          <Badge variant="outline" className="text-emerald-400 border-emerald-500/30 text-[10px]">
                            Bog'langan
                          </Badge>
                        </td>
                      </tr>
                    ))}
                  </tbody>
                </table>
              </div>
            </Card>
          </div>
        )}

        {/* TAB 4: FAILOVER HISTORY LOGS */}
        {tab === 'history' && (
          <div className="space-y-3">
            <div className="font-bold text-sm text-foreground flex items-center gap-2">
              <Clock className="h-4 w-4 text-primary" /> SD-WAN Avtomatik Failover Hodisalari Jurnali
            </div>

            <div className="rounded-lg border border-border bg-card/60 p-3 overflow-x-auto">
              <table className="w-full text-left font-mono text-xs">
                <thead className="border-b border-border/50 text-muted-foreground text-[11px]">
                  <tr>
                    <th className="py-2">Vaqt</th>
                    <th>Ilova Profili</th>
                    <th>Eski Kanal</th>
                    <th>Yangi Kanal</th>
                    <th>Sabab</th>
                    <th>Ko'chish Vaqti</th>
                  </tr>
                </thead>
                <tbody className="divide-y divide-border/20">
                  {failovers.length === 0 ? (
                    <tr>
                      <td colSpan={6} className="py-4 text-center text-muted-foreground">
                        Hozircha failover hodisalari yo'q. Tunnellar sifatini pasaytirib ko'ring.
                      </td>
                    </tr>
                  ) : (
                    failovers.map((f: any, idx: number) => (
                      <tr key={idx} className="hover:bg-muted/30">
                        <td className="py-2 text-muted-foreground">
                          {new Date(f.timestamp * 1000).toLocaleTimeString()}
                        </td>
                        <td className="font-bold text-foreground uppercase">{f.traffic_class}</td>
                        <td className="text-red-400">{f.source_tunnel}</td>
                        <td className="text-emerald-400 font-bold">{f.target_tunnel}</td>
                        <td className="text-muted-foreground text-[11px]">{f.reason}</td>
                        <td className="text-cyan-300 font-bold">{f.failover_duration_ms} ms</td>
                      </tr>
                    ))
                  )}
                </tbody>
              </table>
            </div>
          </div>
        )}
      </div>
    </div>
  )

  if (!win) {
    return (
      <div className="glass flex h-full min-h-0 flex-1 flex-col overflow-hidden rounded-xl shadow-lg">
        <div className="flex items-center gap-2.5 border-b border-border/50 px-4 py-2.5 bg-card/25 shrink-0">
          <Globe className="h-5 w-5 text-cyan-400" />
          <div>
            <div className="text-xs font-semibold text-foreground">Multi-Cloud Overlay & SD-WAN Studio</div>
            <div className="text-[10.5px] text-muted-foreground">VXLAN EVPN, WireGuard VPN va Dinamik SLA Failover</div>
          </div>
        </div>
        {bodyContent}
      </div>
    )
  }

  return (
    <WindowFrame
      win={win}
      icon={<Globe className="h-5 w-5 text-cyan-400" />}
      title="Multi-Cloud Overlay & SD-WAN Studio"
      sub="VXLAN EVPN, WireGuard VPN va Dinamik SLA Failover"
    >
      {bodyContent}
    </WindowFrame>
  )
}
