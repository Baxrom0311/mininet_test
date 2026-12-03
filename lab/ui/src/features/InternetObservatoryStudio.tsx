/**
 * Global Internet Observatory & Architecture Studio
 * Asosiy Internet Qanday Ishlaydi Studiyasi
 * 
 * 6 Interactive Visualizers:
 * 1. 🌐 DNS Ierarxiyasi & Resolver (Root . A-M Anycast, TLDs, Authoritative, DNSSEC)
 * 2. 🗺️ Global BGP & Avtonom Tizimlar (AS) (Tier-1/2/3, IXP peering vs transit, BGP Best Path, RPKI)
 * 3. 🌊 Suvosti Kabellari & Kechikish (MAREA, Dunant, SEA-ME-WE-5, TAT-14, FASTER, 200,000 km/s latency)
 * 4. ⚡ BGP Anycast & CDN Edge (Global 1.1.1.1 Anycast routing, PoP failover, DDoS absorption)
 * 5. 🔒 TLS 1.3 & Kriptografiya (ECDHE X25519 key exchange, X.509 cert chain, AES-256-GCM)
 * 6. 🚀 Life of a Packet (14-Step Timeline from browser click to server and back)
 */

import { useState, useEffect, useMemo, useRef } from 'react'
import {
  Activity,
  ArrowRight,
  CheckCircle2,
  ChevronLeft,
  ChevronRight,
  Globe,
  HelpCircle,
  Key,
  Layers,
  Lock,
  Pause,
  Play,
  RefreshCw,
  RotateCcw,
  Search,
  Server,
  ShieldAlert,
  ShieldCheck,
  Sparkles,
  Zap,
} from 'lucide-react'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Input } from '@/components/ui/input'
import { toast } from '@/components/ui/toast'
import { api, formatApiError } from '@/lib/api'
import {
  loadProject,
  type Win,
} from '@/lib/store'
import {
  ROOT_SERVERS,
  TLD_REGISTRY,
  IXP_REGISTRY,
  SUBSEA_CABLES_CATALOG,
  GLOBAL_CITIES,
  TLS_13_HANDSHAKE_STEPS,
  PACKET_JOURNEY_14_STEPS,
  traceDnsQuery,
  calculateBgpBestPath,
  calculateGlobalLatency,
  simulateAnycastRouting,
  generateMiniInternetProject,
  type RootServerSpec,
  type DnsTraceResult,
  type BgpPathCandidate,
  type LatencyCalcResult,
} from '@/lib/internetObservatory'
import { cn } from '@/lib/utils'
import { WindowFrame } from './WindowFrame'
import { canvasApi } from './Canvas'

interface InternetObservatoryStudioProps {
  win?: Win
}

type TabKey = 'dns' | 'bgp' | 'subsea' | 'anycast' | 'tls' | 'packet'

export function InternetObservatoryStudio({ win }: InternetObservatoryStudioProps) {
  const [activeTab, setActiveTabState] = useState<TabKey>('dns')
  const [loadingTemplate, setLoadingTemplate] = useState(false)

  // ─── Tab 1: DNS State ───
  const [dnsDomain, setDnsDomain] = useState('kun.uz')
  const [dnsQType, setDnsQType] = useState('A')
  const [dnsTracing, setDnsTracing] = useState(false)
  const [dnsResult, setDnsResult] = useState<DnsTraceResult | null>(() => traceDnsQuery('kun.uz', 'A'))
  const [selectedRootServer, setSelectedRootServer] = useState<RootServerSpec>(ROOT_SERVERS[0])

  // ─── Tab 2: BGP State ───
  const [bgpCandidates, setBgpCandidates] = useState<BgpPathCandidate[]>([
    {
      peerName: 'Tier-1 Lumen (AS3356)',
      peerAsn: 3356,
      asPath: [3356, 15169],
      localPref: 200,
      med: 0,
      origin: 'IGP',
      type: 'eBGP',
      rpkiStatus: 'VALID',
    },
    {
      peerName: 'Tier-1 Arelion (AS1299)',
      peerAsn: 1299,
      asPath: [1299, 1299, 15169],
      localPref: 100,
      med: 20,
      origin: 'IGP',
      type: 'eBGP',
      rpkiStatus: 'VALID',
    },
    {
      peerName: 'Tier-1 Cogent (AS174)',
      peerAsn: 174,
      asPath: [174, 15169],
      localPref: 100,
      med: 50,
      origin: 'IGP',
      type: 'eBGP',
      rpkiStatus: 'INVALID',
    },
  ])
  const evaluatedBgpPaths = useMemo(() => calculateBgpBestPath(bgpCandidates), [bgpCandidates])

  // ─── Tab 3: Subsea & Latency State ───
  const [cityA, setCityA] = useState('tashkent')
  const [cityB, setCityB] = useState('frankfurt')
  const [latencyCalc, setLatencyCalc] = useState<LatencyCalcResult>(() => calculateGlobalLatency('tashkent', 'frankfurt'))
  const [selectedCableId, setSelectedCableId] = useState<string>('marea')

  // ─── Tab 4: Anycast State ───
  const [anycastClientCity, setAnycastClientCity] = useState('tashkent')
  const [disabledPops, setDisabledPops] = useState<string[]>([])
  const anycastRoutingResult = useMemo(
    () => simulateAnycastRouting(anycastClientCity, disabledPops),
    [anycastClientCity, disabledPops]
  )

  // ─── Tab 5: TLS 1.3 State ───
  const [tlsStepIndex, setTlsStepIndex] = useState(1)
  const currentTlsStep = useMemo(
    () => TLS_13_HANDSHAKE_STEPS.find((s) => s.step === tlsStepIndex) || TLS_13_HANDSHAKE_STEPS[0],
    [tlsStepIndex]
  )

  // ─── Tab 6: Life of a Packet State ───
  const [packetStep, setPacketStep] = useState(1)
  const [isPlaying, setIsPlaying] = useState(false)
  const playTimerRef = useRef<any>(null)

  useEffect(() => {
    if (isPlaying) {
      playTimerRef.current = setInterval(() => {
        setPacketStep((prev) => {
          if (prev >= PACKET_JOURNEY_14_STEPS.length) {
            setIsPlaying(false)
            return 1
          }
          return prev + 1
        })
      }, 1800)
    } else {
      if (playTimerRef.current) clearInterval(playTimerRef.current)
    }
    return () => {
      if (playTimerRef.current) clearInterval(playTimerRef.current)
    }
  }, [isPlaying])

  // DNS Trace Execution
  const handleRunDnsTrace = async (domainToTrace = dnsDomain) => {
    setDnsTracing(true)
    try {
      // Try backend endpoint if available, fallback to client-side engine
      const res = await api.post<any>('/api/internet/dns-trace', { domain: domainToTrace, qtype: dnsQType })
      if (res && res.steps) {
        setDnsResult(res)
      } else {
        setDnsResult(traceDnsQuery(domainToTrace, dnsQType))
      }
    } catch {
      setDnsResult(traceDnsQuery(domainToTrace, dnsQType))
    } finally {
      setDnsTracing(false)
    }
  }

  // Load Mini-Internet Project Template
  const handleLoadMiniInternet = async () => {
    setLoadingTemplate(true)
    try {
      let projectData: any = null
      try {
        const res = await api.post<any>('/api/internet/mini-internet', {})
        if (res && (res.project || res.devices)) {
          projectData = res.project || res
        }
      } catch {
        /* fallback to client generator */
      }

      if (!projectData) {
        projectData = generateMiniInternetProject()
      }

      loadProject(projectData, true)
      setTimeout(canvasApi.fit, 80)
      toast('⚡ Mini-Internet topologiyasi muvaffaqiyatli yuklandi!', 'ok')
    } catch (e: unknown) {
      toast(`Yuklashda xatolik: ${formatApiError(e)}`, 'error')
    } finally {
      setLoadingTemplate(false)
    }
  }

  // Latency calculation recalculate
  const handleRecalcLatency = async (a = cityA, b = cityB) => {
    try {
      const res = await api.post<any>('/api/internet/subsea-calc', { city_a: a, city_b: b })
      if (res && res.rttMs) {
        setLatencyCalc(res)
      } else {
        setLatencyCalc(calculateGlobalLatency(a, b))
      }
    } catch {
      setLatencyCalc(calculateGlobalLatency(a, b))
    }
  }

  const content = (
    <div className="flex h-full w-full flex-col overflow-hidden bg-background/95 text-foreground">
      {/* ─── Hero Header & Action Bar ─── */}
      <div className="flex flex-wrap items-center justify-between gap-3 border-b border-border/60 bg-card/60 px-4 py-2.5 backdrop-blur">
        <div className="flex items-center gap-3">
          <div className="grid h-9 w-9 place-items-center rounded-xl bg-gradient-to-br from-indigo-500 to-cyan-500 text-white shadow-md shadow-indigo-500/20">
            <Globe className="h-5 w-5 animate-pulse" />
          </div>
          <div>
            <div className="flex items-center gap-2">
              <h1 className="text-sm font-bold tracking-tight text-foreground sm:text-base">
                Global Internet Observatory & Architecture Studio
              </h1>
              <Badge variant="outline" className="border-indigo-500/40 bg-indigo-500/10 text-[10px] text-indigo-400">
                L1–L7 Full Stack
              </Badge>
            </div>
            <p className="text-[11px] text-muted-foreground">
              Asosiy Internet Qanday Ishlaydi Studiyasi: DNS Ierarxiyasi, BGP Avtonom Tizimlari, Suvosti Kabellari, Anycast, TLS 1.3 va Paketning Hayot Yoʻli
            </p>
          </div>
        </div>

        <div className="flex items-center gap-2">
          <Button
            size="sm"
            onClick={handleLoadMiniInternet}
            disabled={loadingTemplate}
            className="h-8 gap-1.5 bg-gradient-to-r from-amber-500 to-indigo-600 font-semibold text-white shadow-sm hover:brightness-110 active:scale-95 transition-all text-xs"
            title="Butun internetni miniatyurada ko'rsatuvchi DNS, BGP Tier-1, IXP va CDN topologiyasini yuklash"
          >
            {loadingTemplate ? (
              <RefreshCw className="h-3.5 w-3.5 animate-spin" />
            ) : (
              <Zap className="h-3.5 w-3.5 fill-current" />
            )}
            <span>⚡ Mini-Internet Topologiyasini Yuklash</span>
          </Button>
        </div>
      </div>

      {/* ─── 6 Interactive Tab Selector ─── */}
      <div className="flex shrink-0 items-center gap-1 overflow-x-auto border-b border-border/40 bg-muted/30 px-3 py-1.5 no-scrollbar">
        {[
          { key: 'dns' as const, label: '🌐 DNS Ierarxiyasi & Resolver', count: '13 Root Anycast' },
          { key: 'bgp' as const, label: '🗺️ Global BGP & Avtonom Tizimlar', count: 'Tier-1/2/3 & IXP' },
          { key: 'subsea' as const, label: '🌊 Suvosti Kabellari & Kechikish', count: '200,000 km/s' },
          { key: 'anycast' as const, label: '⚡ BGP Anycast & CDN Edge', count: '1.1.1.1 PoP Routing' },
          { key: 'tls' as const, label: '🔒 TLS 1.3 & Kriptografiya', count: '1-RTT ECDHE' },
          { key: 'packet' as const, label: '🚀 Life of a Packet (14-Qadam)', count: 'Timeline Player' },
        ].map((tab) => {
          const active = activeTab === tab.key
          return (
            <button
              key={tab.key}
              onClick={() => setActiveTabState(tab.key)}
              className={cn(
                'flex items-center gap-2 rounded-lg px-3 py-1.5 text-xs font-medium transition-all shrink-0 cursor-pointer',
                active
                  ? 'bg-background text-foreground shadow-sm border border-border/60 font-semibold'
                  : 'text-muted-foreground hover:bg-accent/50 hover:text-foreground'
              )}
            >
              <span>{tab.label}</span>
              <span
                className={cn(
                  'rounded px-1.5 py-0.2 text-[9px] font-mono',
                  active ? 'bg-primary/10 text-primary' : 'bg-muted text-muted-foreground'
                )}
              >
                {tab.count}
              </span>
            </button>
          )
        })}
      </div>

      {/* ─── Main Workspace Stage ─── */}
      <div className="flex-1 min-h-0 overflow-y-auto p-3 sm:p-4">
        {/* ==================== TAB 1: DNS IERARXIYASI & RESOLVER ==================== */}
        {activeTab === 'dns' && (
          <div className="flex flex-col gap-4 max-w-7xl mx-auto">
            {/* Top Query & Presets Bar */}
            <div className="glass rounded-xl border border-border/60 p-4 shadow-sm bg-card/40">
              <div className="flex flex-col md:flex-row md:items-center justify-between gap-3">
                <div className="flex-1 min-w-0">
                  <h2 className="text-sm font-semibold flex items-center gap-2">
                    <Globe className="h-4 w-4 text-indigo-400" />
                    <span>Rekursiv DNS Soʻrov Trace & DNSSEC Validatori</span>
                  </h2>
                  <p className="text-xs text-muted-foreground mt-0.5">
                    Kompyuteringizdan chiqqan soʻrov Ildiz (Root Zone .), TLD (.uz, .com) va Avtoritativ serverlar orqali qanday aylanib chiqishini koʻring.
                  </p>
                </div>

                {/* Preset Buttons */}
                <div className="flex items-center gap-1.5 flex-wrap">
                  <span className="text-[11px] text-muted-foreground font-medium mr-1">Namunalar:</span>
                  {['kun.uz', 'google.com', 'cloudflare.com', 'wikipedia.org', 'mit.edu'].map((d) => (
                    <Button
                      key={d}
                      variant="outline"
                      size="xs"
                      onClick={() => {
                        setDnsDomain(d)
                        handleRunDnsTrace(d)
                      }}
                      className={cn(
                        'text-[11px] h-6 px-2',
                        dnsDomain === d ? 'border-primary text-primary bg-primary/5' : 'text-muted-foreground'
                      )}
                    >
                      {d}
                    </Button>
                  ))}
                </div>
              </div>

              {/* Input Form */}
              <div className="mt-3.5 flex flex-col sm:flex-row items-center gap-2">
                <div className="relative flex-1 w-full">
                  <Input
                    value={dnsDomain}
                    onChange={(e) => setDnsDomain(e.target.value)}
                    placeholder="Masalan: kun.uz yoki google.com"
                    className="h-8 pl-8 text-xs font-mono"
                    onKeyDown={(e) => e.key === 'Enter' && handleRunDnsTrace()}
                  />
                  <Search className="absolute left-2.5 top-2.5 h-3.5 w-3.5 text-muted-foreground" />
                </div>

                <div className="flex items-center gap-2 w-full sm:w-auto">
                  <select
                    value={dnsQType}
                    onChange={(e) => setDnsQType(e.target.value)}
                    className="h-8 rounded-md border border-border bg-background px-2.5 text-xs font-mono"
                  >
                    <option value="A">A (IPv4)</option>
                    <option value="AAAA">AAAA (IPv6)</option>
                    <option value="MX">MX (Pochta)</option>
                    <option value="TXT">TXT (SPF/DKIM)</option>
                    <option value="NS">NS (Nom Server)</option>
                  </select>

                  <Button
                    size="sm"
                    onClick={() => handleRunDnsTrace()}
                    disabled={dnsTracing}
                    className="h-8 gap-1.5 bg-indigo-600 hover:bg-indigo-700 text-xs px-3.5 shrink-0"
                  >
                    {dnsTracing ? <RefreshCw className="h-3.5 w-3.5 animate-spin" /> : <Play className="h-3.5 w-3.5" />}
                    <span>Trace Bajarish</span>
                  </Button>
                </div>
              </div>
            </div>

            {/* Visual Resolution Tree & DNSSEC Badge */}
            {dnsResult && (
              <div className="grid grid-cols-1 lg:grid-cols-3 gap-4">
                {/* 5-Step Resolution Chain */}
                <div className="lg:col-span-2 glass rounded-xl border border-border/60 p-4 bg-card/30">
                  <div className="flex items-center justify-between border-b border-border/40 pb-2 mb-3">
                    <div className="flex items-center gap-2">
                      <span className="font-semibold text-xs uppercase tracking-wider text-muted-foreground">
                        Ierarxik Hal Qilish Daraxti (Resolution Steps)
                      </span>
                    </div>
                    <div className="flex items-center gap-2">
                      <Badge className="bg-emerald-500/10 text-emerald-400 border-emerald-500/30 gap-1 text-[10px]">
                        <ShieldCheck className="h-3 w-3" />
                        <span>DNSSEC Zanjiri Tasdiqlandi</span>
                      </Badge>
                      <span className="text-[11px] font-mono text-muted-foreground">
                        Umumiy RTT: <strong className="text-foreground">{dnsResult.totalLatencyMs} ms</strong>
                      </span>
                    </div>
                  </div>

                  <div className="flex flex-col gap-3">
                    {dnsResult.steps.map((step) => (
                      <div
                        key={step.stepIndex}
                        className="relative rounded-lg border border-border/50 bg-background/50 p-3 hover:border-indigo-500/40 transition-colors"
                      >
                        <div className="flex flex-wrap items-center justify-between gap-1 mb-1.5">
                          <div className="flex items-center gap-2">
                            <span
                              className={cn(
                                'px-1.5 py-0.5 rounded text-[10px] font-bold font-mono',
                                step.tier === 'STUB'
                                  ? 'bg-amber-500/10 text-amber-400'
                                  : step.tier === 'ROOT'
                                  ? 'bg-rose-500/10 text-rose-400'
                                  : step.tier === 'TLD'
                                  ? 'bg-cyan-500/10 text-cyan-400'
                                  : step.tier === 'AUTH'
                                  ? 'bg-indigo-500/10 text-indigo-400'
                                  : 'bg-emerald-500/10 text-emerald-400'
                              )}
                            >
                              [{step.tier}]
                            </span>
                            <span className="text-xs font-bold text-foreground">{step.title}</span>
                          </div>
                          <div className="flex items-center gap-2 text-[10px] font-mono text-muted-foreground">
                            <span>{step.server}</span>
                            <span className="text-indigo-400">+{step.latencyMs} ms</span>
                          </div>
                        </div>

                        <p className="text-[11px] text-muted-foreground mb-2">{step.details}</p>

                        <div className="rounded bg-black/40 p-2 font-mono text-[11px] text-emerald-300/90 flex flex-col gap-0.5">
                          <div className="text-[10px] text-slate-400 mb-0.5">→ {step.query}</div>
                          {step.records.map((r, i) => (
                            <div key={i} className="flex items-center gap-1.5">
                              <span className="text-slate-500 select-none">↳</span>
                              <span>{r}</span>
                            </div>
                          ))}
                        </div>
                      </div>
                    ))}
                  </div>

                  {/* Final Resolved IP Hero Card */}
                  <div className="mt-3 rounded-lg border border-indigo-500/40 bg-gradient-to-r from-indigo-950/40 to-cyan-950/20 p-3 flex items-center justify-between">
                    <div>
                      <span className="text-[10px] uppercase font-bold tracking-wider text-indigo-400">Hal Qilingan IP Manzil</span>
                      <div className="text-base font-mono font-bold text-white mt-0.5">{dnsResult.resolvedIp}</div>
                    </div>
                    <div className="text-right">
                      <span className="text-[10px] text-muted-foreground">TTL</span>
                      <div className="text-xs font-mono text-emerald-400">300 sekund</div>
                    </div>
                  </div>
                </div>

                {/* 13 Root Servers Grid & Selected Inspector */}
                <div className="flex flex-col gap-3">
                  <div className="glass rounded-xl border border-border/60 p-3.5 bg-card/40">
                    <h3 className="text-xs font-bold uppercase tracking-wider text-muted-foreground mb-2 flex items-center gap-1.5">
                      <Server className="h-3.5 w-3.5 text-indigo-400" />
                      <span>13 Ta Ildiz (Root A–M) Anycast Klasterlari</span>
                    </h3>
                    <p className="text-[11px] text-muted-foreground mb-3">
                      Dunyo boʻylab tarqalgan 1,500+ Anycast tugunlari. Boshqaruvchi operator va IP maʼlumotlarini koʻrish uchun tanlang:
                    </p>

                    <div className="grid grid-cols-4 sm:grid-cols-7 lg:grid-cols-4 gap-1.5">
                      {ROOT_SERVERS.map((root) => {
                        const isSelected = selectedRootServer.letter === root.letter
                        return (
                          <button
                            key={root.letter}
                            onClick={() => setSelectedRootServer(root)}
                            className={cn(
                              'flex flex-col items-center justify-center p-2 rounded-lg border text-center transition-all cursor-pointer',
                              isSelected
                                ? 'border-indigo-500 bg-indigo-500/15 shadow-sm font-bold text-indigo-300'
                                : 'border-border/60 bg-background/50 hover:border-indigo-500/50 text-foreground'
                            )}
                          >
                            <span className="text-sm font-mono font-black">{root.letter}</span>
                            <span className="text-[9px] text-muted-foreground truncate w-full">{root.operator.split(' ')[0]}</span>
                          </button>
                        )
                      })}
                    </div>

                    {/* Selected Root Details */}
                    {selectedRootServer && (
                      <div className="mt-3.5 rounded-lg border border-border/60 bg-background/60 p-3 text-xs">
                        <div className="flex items-center justify-between mb-1">
                          <span className="font-bold text-foreground">
                            {selectedRootServer.hostname} [{selectedRootServer.letter}-Root]
                          </span>
                          <Badge variant="outline" className="text-[9px] font-mono">
                            ASN {selectedRootServer.asn}
                          </Badge>
                        </div>
                        <div className="flex flex-col gap-1 text-[11px] text-muted-foreground mt-2 font-mono">
                          <div>
                            <strong className="text-foreground font-sans">Operator:</strong> {selectedRootServer.operator} ({selectedRootServer.operatorCountry})
                          </div>
                          <div>
                            <strong className="text-foreground font-sans">IPv4:</strong> {selectedRootServer.ipv4}
                          </div>
                          <div className="truncate">
                            <strong className="text-foreground font-sans">IPv6:</strong> {selectedRootServer.ipv6}
                          </div>
                          <div>
                            <strong className="text-foreground font-sans">Anycast Saytlari:</strong>{' '}
                            <span className="text-emerald-400 font-bold">{selectedRootServer.anycastSites} ta global lokatsiya</span>
                          </div>
                          <div>
                            <strong className="text-foreground font-sans">Dasturiy Taʼminot:</strong> {selectedRootServer.software}
                          </div>
                        </div>
                      </div>
                    )}
                  </div>

                  {/* TLD Registry Reference */}
                  <div className="glass rounded-xl border border-border/60 p-3.5 bg-card/40">
                    <h3 className="text-xs font-bold uppercase tracking-wider text-muted-foreground mb-2 flex items-center gap-1.5">
                      <Layers className="h-3.5 w-3.5 text-cyan-400" />
                      <span>TLD Registraturasi (.uz, .com, .org)</span>
                    </h3>
                    <div className="flex flex-col gap-2">
                      {Object.values(TLD_REGISTRY).map((tld) => (
                        <div key={tld.tld} className="rounded border border-border/40 bg-background/40 p-2 text-xs">
                          <div className="flex items-center justify-between">
                            <span className="font-bold font-mono text-cyan-400">{tld.tld}</span>
                            <span className="text-[10px] text-muted-foreground">{tld.totalDomainsEst}</span>
                          </div>
                          <div className="text-[11px] text-muted-foreground mt-0.5">{tld.registry}</div>
                        </div>
                      ))}
                    </div>
                  </div>
                </div>
              </div>
            )}
          </div>
        )}

        {/* ==================== TAB 2: GLOBAL BGP & AVTONOM TIZIMLAR ==================== */}
        {activeTab === 'bgp' && (
          <div className="flex flex-col gap-4 max-w-7xl mx-auto">
            {/* Hierarchy Overview Cards */}
            <div className="grid grid-cols-1 md:grid-cols-4 gap-3">
              <div className="glass rounded-xl border border-sky-500/30 p-3.5 bg-sky-950/10">
                <div className="flex items-center justify-between mb-1.5">
                  <span className="text-xs font-bold text-sky-400 uppercase tracking-wider">Tier-1 Operatorlar</span>
                  <Badge variant="outline" className="text-[10px] border-sky-500/40 text-sky-400">Transit-Free</Badge>
                </div>
                <p className="text-[11px] text-muted-foreground">
                  Global Internet magistralining asosi (Lumen AS3356, Arelion AS1299, Cogent AS174, NTT, HE). Hech kimga tranzit toʻlamaydi, faqat oʻzaro bepul bogʻlanadi.
                </p>
              </div>

              <div className="glass rounded-xl border border-emerald-500/30 p-3.5 bg-emerald-950/10">
                <div className="flex items-center justify-between mb-1.5">
                  <span className="text-xs font-bold text-emerald-400 uppercase tracking-wider">Tier-2 Mintaqaviy ISP</span>
                  <Badge variant="outline" className="text-[10px] border-emerald-500/40 text-emerald-400">Tranzit + Piring</Badge>
                </div>
                <p className="text-[11px] text-muted-foreground">
                  Oʻzbektelekom AS2852, RETN AS9002, Rostelecom. Tier-1 lardan global IP tranzit sotib oladi va mahalliy provayderlarga sotadi.
                </p>
              </div>

              <div className="glass rounded-xl border border-amber-500/30 p-3.5 bg-amber-950/10">
                <div className="flex items-center justify-between mb-1.5">
                  <span className="text-xs font-bold text-amber-400 uppercase tracking-wider">Hyperscalers & CDN</span>
                  <Badge variant="outline" className="text-[10px] border-amber-500/40 text-amber-400">Content Edge</Badge>
                </div>
                <p className="text-[11px] text-muted-foreground">
                  Google AS15169, Cloudflare AS13335, AWS AS16509. Global trafikning 65%+ manbai. IXP larda toʻgʻridan-toʻgʻri piring qiladi.
                </p>
              </div>

              <div className="glass rounded-xl border border-purple-500/30 p-3.5 bg-purple-950/10">
                <div className="flex items-center justify-between mb-1.5">
                  <span className="text-xs font-bold text-purple-400 uppercase tracking-wider">IXP Almashinuv</span>
                  <Badge variant="outline" className="text-[10px] border-purple-500/40 text-purple-400">Settlement-Free</Badge>
                </div>
                <p className="text-[11px] text-muted-foreground">
                  DE-CIX (16 Tbps), AMS-IX (12 Tbps), TAS-IX (1.4 Tbps). Provayderlar bepul va toʻgʻridan-toʻgʻri trafik almashadigan neytral fabrika.
                </p>
              </div>
            </div>

            {/* Interactive BGP Best Path Selection Calculator */}
            <div className="glass rounded-xl border border-border/60 p-4 bg-card/40">
              <div className="flex flex-col md:flex-row md:items-center justify-between gap-3 border-b border-border/40 pb-3 mb-4">
                <div>
                  <h3 className="text-sm font-bold flex items-center gap-2">
                    <Zap className="h-4 w-4 text-amber-400" />
                    <span>BGP Best Path Selection Hisoblagichi (RFC 4271 & RPKI ROV)</span>
                  </h3>
                  <p className="text-xs text-muted-foreground">
                    BGP marshrutizatori bir nechta tranzit provayderlardan bir xil IP prefiksni (masalan 142.250.0.0/16) qabul qilganda qaysi birini gʻolib deb tanlashini sinab koʻring.
                  </p>
                </div>
                <Button
                  size="xs"
                  variant="outline"
                  onClick={() => {
                    // Reset to interesting scenario
                    setBgpCandidates([
                      { peerName: 'Tier-1 Lumen (AS3356)', peerAsn: 3356, asPath: [3356, 15169], localPref: 200, med: 0, origin: 'IGP', type: 'eBGP', rpkiStatus: 'VALID' },
                      { peerName: 'Tier-1 Arelion (AS1299)', peerAsn: 1299, asPath: [1299, 1299, 15169], localPref: 100, med: 20, origin: 'IGP', type: 'eBGP', rpkiStatus: 'VALID' },
                      { peerName: 'Tier-1 Cogent (AS174)', peerAsn: 174, asPath: [174, 15169], localPref: 100, med: 50, origin: 'IGP', type: 'eBGP', rpkiStatus: 'INVALID' },
                    ])
                    toast("BGP parametrlari tiklandi", 'ok')
                  }}
                  className="text-xs"
                >
                  <RotateCcw className="h-3 w-3 mr-1" />
                  Qayta oʻrnatish
                </Button>
              </div>

              {/* BGP Candidate Path Editor Table */}
              <div className="flex flex-col gap-3">
                {evaluatedBgpPaths.map((cand, idx) => (
                  <div
                    key={idx}
                    className={cn(
                      'rounded-xl border p-3.5 transition-all',
                      cand.isBest
                        ? 'border-amber-500/60 bg-amber-950/15 shadow-md shadow-amber-500/10'
                        : cand.rpkiStatus === 'INVALID'
                        ? 'border-rose-500/40 bg-rose-950/10 opacity-75'
                        : 'border-border/50 bg-background/50'
                    )}
                  >
                    <div className="flex flex-wrap items-center justify-between gap-2 mb-2">
                      <div className="flex items-center gap-2">
                        {cand.isBest ? (
                          <Badge className="bg-amber-500 text-black font-bold text-xs gap-1">
                            🏆 GʻOLIB MARSHRUT
                          </Badge>
                        ) : (
                          <Badge variant="outline" className="text-muted-foreground text-xs">
                            Zaxira Yoʻl #{idx + 1}
                          </Badge>
                        )}
                        <span className="font-bold text-sm text-foreground">{cand.peerName}</span>
                        <span className="text-xs font-mono text-muted-foreground">(ASN {cand.peerAsn})</span>
                      </div>

                      <div className="flex items-center gap-2">
                        {/* RPKI Status Badge */}
                        <Badge
                          className={cn(
                            'text-[10px] font-mono gap-1',
                            cand.rpkiStatus === 'VALID'
                              ? 'bg-emerald-500/15 text-emerald-400 border-emerald-500/30'
                              : cand.rpkiStatus === 'INVALID'
                              ? 'bg-rose-500/15 text-rose-400 border-rose-500/30'
                              : 'bg-slate-500/15 text-slate-400 border-slate-500/30'
                          )}
                        >
                          {cand.rpkiStatus === 'VALID' ? (
                            <ShieldCheck className="h-3 w-3" />
                          ) : cand.rpkiStatus === 'INVALID' ? (
                            <ShieldAlert className="h-3 w-3" />
                          ) : (
                            <HelpCircle className="h-3 w-3" />
                          )}
                          <span>RPKI {cand.rpkiStatus}</span>
                        </Badge>
                      </div>
                    </div>

                    {/* Interactive attribute controls */}
                    <div className="grid grid-cols-2 sm:grid-cols-4 gap-2.5 my-2.5 font-mono text-xs">
                      <div className="rounded bg-background/80 p-2 border border-border/40">
                        <span className="text-[10px] text-muted-foreground block font-sans">LOCAL_PREF (Yuqori afzal)</span>
                        <div className="flex items-center gap-1 mt-1">
                          <Input
                            type="number"
                            value={cand.localPref}
                            onChange={(e) => {
                              const val = Number(e.target.value) || 0
                              setBgpCandidates((prev) =>
                                prev.map((p, i) => (i === idx ? { ...p, localPref: val } : p))
                              )
                            }}
                            className="h-7 text-xs font-mono font-bold"
                          />
                        </div>
                      </div>

                      <div className="rounded bg-background/80 p-2 border border-border/40">
                        <span className="text-[10px] text-muted-foreground block font-sans">AS_PATH Hoplar</span>
                        <div className="flex items-center gap-1 mt-1 text-sky-400 font-bold truncate">
                          <span>{cand.asPath.join(' → ')}</span>
                          <span className="text-[10px] text-muted-foreground ml-auto">({cand.asPath.length} hop)</span>
                        </div>
                      </div>

                      <div className="rounded bg-background/80 p-2 border border-border/40">
                        <span className="text-[10px] text-muted-foreground block font-sans">MED (Past afzal)</span>
                        <div className="flex items-center gap-1 mt-1">
                          <Input
                            type="number"
                            value={cand.med}
                            onChange={(e) => {
                              const val = Number(e.target.value) || 0
                              setBgpCandidates((prev) =>
                                prev.map((p, i) => (i === idx ? { ...p, med: val } : p))
                              )
                            }}
                            className="h-7 text-xs font-mono"
                          />
                        </div>
                      </div>

                      <div className="rounded bg-background/80 p-2 border border-border/40">
                        <span className="text-[10px] text-muted-foreground block font-sans">RPKI ROA Holati</span>
                        <select
                          value={cand.rpkiStatus}
                          onChange={(e) => {
                            const val = e.target.value as any
                            setBgpCandidates((prev) =>
                              prev.map((p, i) => (i === idx ? { ...p, rpkiStatus: val } : p))
                            )
                          }}
                          className="h-7 w-full rounded border border-border bg-background px-1.5 text-xs font-mono mt-1"
                        >
                          <option value="VALID">VALID (Toʻgʻri Origin)</option>
                          <option value="INVALID">INVALID (Hijack xavfi)</option>
                          <option value="NOT_FOUND">NOT_FOUND (Roʻyxatsiz)</option>
                        </select>
                      </div>
                    </div>

                    {/* Decision reason */}
                    <div className="text-[11px] font-mono text-muted-foreground mt-2 flex items-center gap-1.5">
                      <span className="text-foreground font-sans font-semibold">Qaror sababi:</span>
                      <span className={cand.isBest ? 'text-amber-400 font-bold' : 'text-slate-400'}>
                        {cand.decisionReason}
                      </span>
                    </div>
                  </div>
                ))}
              </div>
            </div>

            {/* IXPs and Peering Matrix Grid */}
            <div className="grid grid-cols-1 md:grid-cols-2 gap-4">
              <div className="glass rounded-xl border border-border/60 p-4 bg-card/40">
                <h3 className="text-xs font-bold uppercase tracking-wider text-muted-foreground mb-2 flex items-center gap-2">
                  <Globe className="h-4 w-4 text-cyan-400" />
                  <span>Global Internet Almashinuv Nuqtalari (IXP)</span>
                </h3>
                <div className="flex flex-col gap-2">
                  {IXP_REGISTRY.map((ixp) => (
                    <div key={ixp.id} className="rounded-lg border border-border/40 bg-background/50 p-2.5 text-xs">
                      <div className="flex items-center justify-between mb-1">
                        <span className="font-bold text-foreground">{ixp.name}</span>
                        <Badge variant="outline" className="text-[10px] font-mono text-cyan-400">
                          {ixp.peakTrafficTbps} Tbps Peak
                        </Badge>
                      </div>
                      <div className="flex items-center justify-between text-[11px] text-muted-foreground font-mono">
                        <span>{ixp.city}, {ixp.country}</span>
                        <span>{ixp.memberCount} ta aʼzo operatorlar</span>
                      </div>
                    </div>
                  ))}
                </div>
              </div>

              <div className="glass rounded-xl border border-border/60 p-4 bg-card/40">
                <h3 className="text-xs font-bold uppercase tracking-wider text-muted-foreground mb-2 flex items-center gap-2">
                  <ShieldCheck className="h-4 w-4 text-indigo-400" />
                  <span>Tranzit vs Piring Iqtisodiyoti (95th Percentile)</span>
                </h3>
                <div className="text-xs text-muted-foreground flex flex-col gap-2">
                  <div className="rounded border border-indigo-500/30 bg-indigo-950/15 p-2.5">
                    <span className="font-bold text-indigo-300 block mb-0.5">IP Tranzit (Pullik):</span>
                    Provayder boshqa Tier-1/2 operatorga har megabit yoki gigabit trafik uchun toʻlov qiladi (95-foizli hisob-kitob modeli). Trafik koʻpaysa xarajat oshadi.
                  </div>
                  <div className="rounded border border-emerald-500/30 bg-emerald-950/15 p-2.5">
                    <span className="font-bold text-emerald-300 block mb-0.5">Settlement-Free Peering (Bepul):</span>
                    Ikkita tarmoq (masalan Uztelecom va Google yoki Cloudflare) IXP orqali bir-birlariga toʻlov qilmasdan toʻgʻridan-toʻgʻri trafik almashadi. Kechikish (latency) keskin kamayadi.
                  </div>
                </div>
              </div>
            </div>
          </div>
        )}

        {/* ==================== TAB 3: SUVOSTI KABELLARI & KECHIKISH ==================== */}
        {activeTab === 'subsea' && (
          <div className="flex flex-col gap-4 max-w-7xl mx-auto">
            {/* Latency Physics Explainer Banner */}
            <div className="glass rounded-xl border border-cyan-500/30 p-4 bg-gradient-to-r from-cyan-950/20 to-indigo-950/20">
              <div className="flex flex-col md:flex-row md:items-center justify-between gap-3">
                <div>
                  <h2 className="text-sm font-bold text-foreground flex items-center gap-2">
                    <Activity className="h-4 w-4 text-cyan-400" />
                    <span>Optik Toladagi Yorugʻlik Tezligi: c_fiber ≈ 200,000 km/s (5 µs / km)</span>
                  </h2>
                  <p className="text-xs text-muted-foreground mt-0.5">
                    Vakuumda yorugʻlik tezligi 300,000 km/s boʻlsa-da, kvars shisha tolasining sinish koʻrsatkichi (n ≈ 1.4682) tufayli tezlik 204,190 km/s ga tushadi. Har 100 km optik tola kamida 1 ms RTT kechikish olib keladi.
                  </p>
                </div>
              </div>
            </div>

            {/* Interactive Global Latency Calculator */}
            <div className="glass rounded-xl border border-border/60 p-4 bg-card/40">
              <h3 className="text-xs font-bold uppercase tracking-wider text-muted-foreground mb-3 flex items-center gap-1.5">
                <Globe className="h-4 w-4 text-cyan-400" />
                <span>Global Shaharlararo Kechikish Hisoblagichi (Subsea & Terrestrial RTT)</span>
              </h3>

              <div className="grid grid-cols-1 sm:grid-cols-2 md:grid-cols-5 gap-3 items-end">
                <div className="md:col-span-2">
                  <label className="text-[11px] font-medium text-muted-foreground mb-1 block">A Nuqta (Chiqish Shahri):</label>
                  <select
                    value={cityA}
                    onChange={(e) => {
                      setCityA(e.target.value)
                      handleRecalcLatency(e.target.value, cityB)
                    }}
                    className="h-8 w-full rounded-md border border-border bg-background px-2.5 text-xs font-medium"
                  >
                    {Object.values(GLOBAL_CITIES).map((c) => (
                      <option key={c.id} value={c.id}>{c.name} ({c.country})</option>
                    ))}
                  </select>
                </div>

                <div className="flex items-center justify-center pb-1">
                  <ArrowRight className="h-4 w-4 text-muted-foreground" />
                </div>

                <div className="md:col-span-2">
                  <label className="text-[11px] font-medium text-muted-foreground mb-1 block">B Nuqta (Manzil Shahri):</label>
                  <select
                    value={cityB}
                    onChange={(e) => {
                      setCityB(e.target.value)
                      handleRecalcLatency(cityA, e.target.value)
                    }}
                    className="h-8 w-full rounded-md border border-border bg-background px-2.5 text-xs font-medium"
                  >
                    {Object.values(GLOBAL_CITIES).map((c) => (
                      <option key={c.id} value={c.id}>{c.name} ({c.country})</option>
                    ))}
                  </select>
                </div>
              </div>

              {/* Calculated Metrics Display */}
              {latencyCalc && (
                <div className="grid grid-cols-2 md:grid-cols-4 gap-3 mt-4">
                  <div className="rounded-lg border border-border/50 bg-background/50 p-3">
                    <span className="text-[10px] text-muted-foreground uppercase font-mono">Geodezik Masofa</span>
                    <div className="text-base font-bold font-mono text-foreground mt-0.5">
                      {latencyCalc.geodesicKm.toLocaleString()} km
                    </div>
                    <span className="text-[10px] text-slate-400">Tekis havo yoʻli (Haversine)</span>
                  </div>

                  <div className="rounded-lg border border-border/50 bg-background/50 p-3">
                    <span className="text-[10px] text-muted-foreground uppercase font-mono">Real Tola Masofasi</span>
                    <div className="text-base font-bold font-mono text-cyan-400 mt-0.5">
                      {latencyCalc.fiberRoutingKm.toLocaleString()} km
                    </div>
                    <span className="text-[10px] text-slate-400">1.32x koʻpaytuvchi (trenching)</span>
                  </div>

                  <div className="rounded-lg border border-border/50 bg-background/50 p-3">
                    <span className="text-[10px] text-muted-foreground uppercase font-mono">Optik Tarqalish (1-Way)</span>
                    <div className="text-base font-bold font-mono text-amber-400 mt-0.5">
                      {latencyCalc.propagationDelayOneWayMs} ms
                    </div>
                    <span className="text-[10px] text-slate-400">@ 200,000 km/s tola tezligi</span>
                  </div>

                  <div className="rounded-lg border border-indigo-500/40 bg-indigo-950/20 p-3">
                    <span className="text-[10px] text-indigo-400 uppercase font-mono font-bold">Kutilgan RTT Ping</span>
                    <div className="text-xl font-black font-mono text-white mt-0.5">
                      {latencyCalc.rttMs} ms
                    </div>
                    <span className="text-[10px] text-emerald-400 font-mono">+EDFA & router navbati</span>
                  </div>
                </div>
              )}
            </div>

            {/* Subsea Cables Catalog */}
            <div className="glass rounded-xl border border-border/60 p-4 bg-card/40">
              <h3 className="text-xs font-bold uppercase tracking-wider text-muted-foreground mb-3 flex items-center gap-1.5">
                <Globe className="h-4 w-4 text-indigo-400" />
                <span>Asosiy Xalqaro Suvosti Optik Magistrallari (Subsea Cables)</span>
              </h3>

              <div className="grid grid-cols-1 md:grid-cols-2 lg:grid-cols-3 gap-3">
                {SUBSEA_CABLES_CATALOG.map((cable) => {
                  const isSelected = selectedCableId === cable.id
                  return (
                    <div
                      key={cable.id}
                      onClick={() => setSelectedCableId(cable.id)}
                      className={cn(
                        'rounded-xl border p-3.5 transition-all cursor-pointer flex flex-col justify-between',
                        isSelected
                          ? 'border-indigo-500 bg-indigo-950/20 shadow-md'
                          : 'border-border/50 bg-background/50 hover:border-indigo-500/40'
                      )}
                    >
                      <div>
                        <div className="flex items-center justify-between mb-1">
                          <span className="font-bold text-xs text-foreground">{cable.name}</span>
                          <Badge variant="outline" className="text-[10px] font-mono text-cyan-400">
                            {cable.rfsYear} yil
                          </Badge>
                        </div>

                        <p className="text-[11px] text-muted-foreground my-1.5 line-clamp-2">
                          {cable.description}
                        </p>

                        <div className="flex flex-col gap-1 text-[11px] font-mono text-muted-foreground my-2">
                          <div><strong className="text-foreground font-sans">Uzunligi:</strong> {cable.lengthKm.toLocaleString()} km</div>
                          <div><strong className="text-foreground font-sans">Sigʻimi:</strong> <span className="text-emerald-400 font-bold">{cable.designCapacityTbps} Tbps</span> ({cable.fiberPairs} juft tola)</div>
                          <div><strong className="text-foreground font-sans">Egalari:</strong> {cable.owners.join(', ')}</div>
                        </div>
                      </div>

                      <div className="rounded bg-black/30 p-2 text-[10px] font-mono text-slate-300 mt-2">
                        <span className="text-indigo-400 font-sans block mb-0.5">Sohil stansiyalari (Landing Points):</span>
                        {cable.landingPoints.join(' ↔ ')}
                      </div>
                    </div>
                  )
                })}
              </div>
            </div>
          </div>
        )}

        {/* ==================== TAB 4: BGP ANYCAST & CDN EDGE ==================== */}
        {activeTab === 'anycast' && (
          <div className="flex flex-col gap-4 max-w-7xl mx-auto">
            {/* Anycast Mechanism Header */}
            <div className="glass rounded-xl border border-amber-500/30 p-4 bg-gradient-to-r from-amber-950/20 to-indigo-950/20">
              <div className="flex flex-col md:flex-row md:items-center justify-between gap-3">
                <div>
                  <h2 className="text-sm font-bold text-foreground flex items-center gap-2">
                    <Zap className="h-4 w-4 text-amber-400" />
                    <span>BGP Anycast Qanday Ishlaydi? (Yagona 1.1.1.1 IP Manzili, 10+ Global PoP)</span>
                  </h2>
                  <p className="text-xs text-muted-foreground mt-0.5">
                    Unicast dan farqli oʻlaroq, Anycast da bir xil IP manzil (masalan Cloudflare 1.1.1.1 yoki Google 8.8.8.8) butun dunyodagi oʻnlab serverlardan BGP orqali eʼlon qilinadi. Har bir foydalanuvchi BGP marshrutizatsiyasi boʻyicha oʻziga eng yaqin tugunga boradi.
                  </p>
                </div>
              </div>
            </div>

            {/* Client Location & Failover Simulation */}
            <div className="glass rounded-xl border border-border/60 p-4 bg-card/40">
              <div className="flex flex-col md:flex-row md:items-center justify-between gap-3 border-b border-border/40 pb-3 mb-4">
                <div className="flex items-center gap-3">
                  <span className="text-xs font-semibold text-muted-foreground">Mijoz joylashuvi:</span>
                  <select
                    value={anycastClientCity}
                    onChange={(e) => setAnycastClientCity(e.target.value)}
                    className="h-8 rounded-md border border-border bg-background px-2.5 text-xs font-medium"
                  >
                    {Object.values(GLOBAL_CITIES).map((c) => (
                      <option key={c.id} value={c.id}>{c.name} ({c.country})</option>
                    ))}
                  </select>
                </div>

                <div className="flex items-center gap-2">
                  <span className="text-xs text-muted-foreground">Eng yaqin Anycast PoP:</span>
                  <Badge className="bg-emerald-500/20 text-emerald-400 border-emerald-500/40 text-xs font-bold gap-1">
                    <CheckCircle2 className="h-3.5 w-3.5" />
                    <span>{anycastRoutingResult.bestPop.city} ({anycastRoutingResult.bestRttMs} ms)</span>
                  </Badge>
                </div>
              </div>

              {/* Explanation Banner */}
              <div className="rounded-lg border border-indigo-500/30 bg-indigo-950/20 p-3 text-xs text-indigo-200 mb-4 flex items-center gap-2">
                <Sparkles className="h-4 w-4 text-indigo-400 shrink-0" />
                <span>{anycastRoutingResult.explanation}</span>
              </div>

              {/* PoP Grid with Outage Toggles */}
              <div className="grid grid-cols-1 sm:grid-cols-2 md:grid-cols-4 gap-3">
                {anycastRoutingResult.allPopsWithLatency.map((item) => {
                  const isWinning = item.status === 'OPTIMAL'
                  const isOffline = item.status === 'OFFLINE'
                  return (
                    <div
                      key={item.pop.id}
                      className={cn(
                        'rounded-xl border p-3.5 transition-all flex flex-col justify-between',
                        isWinning
                          ? 'border-emerald-500 bg-emerald-950/20 shadow-md ring-1 ring-emerald-500/30'
                          : isOffline
                          ? 'border-rose-500/40 bg-rose-950/10 opacity-60'
                          : 'border-border/50 bg-background/50'
                      )}
                    >
                      <div>
                        <div className="flex items-center justify-between mb-1.5">
                          <span className="font-bold text-xs text-foreground flex items-center gap-1.5">
                            <Server className={cn('h-3.5 w-3.5', isWinning ? 'text-emerald-400' : 'text-slate-400')} />
                            <span>{item.pop.city} PoP</span>
                          </span>
                          {isWinning ? (
                            <Badge className="bg-emerald-500 text-black text-[9px] font-bold">Faol (Optimal)</Badge>
                          ) : isOffline ? (
                            <Badge className="bg-rose-500/20 text-rose-400 text-[9px]">Oʻchirilgan</Badge>
                          ) : (
                            <Badge variant="outline" className="text-[9px] text-muted-foreground">Zaxira</Badge>
                          )}
                        </div>

                        <div className="text-[11px] font-mono text-muted-foreground flex flex-col gap-1 my-2">
                          <div>Eʼlon IP: <strong className="text-foreground font-mono">{item.pop.ipAnnounced}</strong></div>
                          <div>AS Raqami: ASN {item.pop.asn} (Cloudflare)</div>
                          <div>Sigʻimi: {item.pop.capacityGbps} Gbps Edge</div>
                          <div>
                            Kechikish: <strong className={isWinning ? 'text-emerald-400' : 'text-slate-400'}>
                              {isOffline ? 'Cheksiz (Offline)' : `${item.rttMs} ms RTT`}
                            </strong>
                          </div>
                        </div>
                      </div>

                      <div className="pt-2 border-t border-border/40 mt-2 flex items-center justify-between">
                        <span className="text-[10px] text-muted-foreground">Hizmatdan chiqarish:</span>
                        <Button
                          size="xs"
                          variant={isOffline ? 'outline' : 'destructive'}
                          onClick={() => {
                            if (isOffline) {
                              setDisabledPops((prev) => prev.filter((id) => id !== item.pop.id))
                              toast(`${item.pop.city} PoP qayta faollashtirildi (BGP Announce)`, 'ok')
                            } else {
                              setDisabledPops((prev) => [...prev, item.pop.id])
                              toast(`${item.pop.city} PoP oʻchirildi (BGP Withdraw -> Failover)`, 'warn')
                            }
                          }}
                          className="h-6 text-[10px] px-2"
                        >
                          {isOffline ? 'Tiklash' : 'Oʻchirish'}
                        </Button>
                      </div>
                    </div>
                  )
                })}
              </div>
            </div>
          </div>
        )}

        {/* ==================== TAB 5: TLS 1.3 & KRIPTOGRAFIYA ==================== */}
        {activeTab === 'tls' && (
          <div className="flex flex-col gap-4 max-w-7xl mx-auto">
            {/* TLS 1.3 vs 1.2 Comparison Bar */}
            <div className="glass rounded-xl border border-indigo-500/30 p-4 bg-gradient-to-r from-indigo-950/20 to-purple-950/20">
              <div className="flex flex-col md:flex-row md:items-center justify-between gap-3">
                <div>
                  <h2 className="text-sm font-bold text-foreground flex items-center gap-2">
                    <Lock className="h-4 w-4 text-indigo-400" />
                    <span>TLS 1.3 Handshake & Kriptografiya Arxitekturasi (RFC 8446)</span>
                  </h2>
                  <p className="text-xs text-muted-foreground mt-0.5">
                    Nega TLS 1.3 xavfsiz va tez? 2-RTT dan 1-RTT gacha qisqargan ulanish, Forward Secrecy (ECDHE X25519), va server sertifikatining toʻliq shifrlanishi.
                  </p>
                </div>
                <div className="flex items-center gap-2">
                  <Badge className="bg-indigo-500/20 text-indigo-300 border-indigo-500/40 text-xs font-mono">1-RTT Handshake</Badge>
                  <Badge className="bg-emerald-500/20 text-emerald-300 border-emerald-500/40 text-xs font-mono">Zero Plaintext Leak</Badge>
                </div>
              </div>
            </div>

            {/* Interactive Step Navigator */}
            <div className="grid grid-cols-1 lg:grid-cols-3 gap-4">
              {/* Step Sequence List */}
              <div className="flex flex-col gap-2">
                <span className="text-xs font-bold uppercase tracking-wider text-muted-foreground px-1">
                  Handshake Qadamlari (Bosqichlar)
                </span>
                {TLS_13_HANDSHAKE_STEPS.map((step) => {
                  const isCurrent = step.step === tlsStepIndex
                  return (
                    <button
                      key={step.step}
                      onClick={() => setTlsStepIndex(step.step)}
                      className={cn(
                        'flex items-center justify-between rounded-xl border p-3 text-left transition-all cursor-pointer',
                        isCurrent
                          ? 'border-indigo-500 bg-indigo-950/30 shadow-md ring-1 ring-indigo-500/40'
                          : 'border-border/50 bg-background/50 hover:border-indigo-500/30'
                      )}
                    >
                      <div className="flex items-center gap-2.5">
                        <div
                          className={cn(
                            'grid h-6 w-6 place-items-center rounded-full text-xs font-bold font-mono',
                            isCurrent ? 'bg-indigo-500 text-white' : 'bg-muted text-muted-foreground'
                          )}
                        >
                          {step.step}
                        </div>
                        <div>
                          <div className="text-xs font-bold text-foreground">{step.title}</div>
                          <div className="text-[10px] text-muted-foreground truncate max-w-[200px]">{step.summaryUz}</div>
                        </div>
                      </div>
                      <Badge variant="outline" className="text-[9px] font-mono shrink-0">
                        {step.badgeText}
                      </Badge>
                    </button>
                  )
                })}
              </div>

              {/* Step Deep-Dive Inspector */}
              <div className="lg:col-span-2 glass rounded-xl border border-border/60 p-4 bg-card/40 flex flex-col justify-between">
                <div>
                  <div className="flex items-center justify-between border-b border-border/40 pb-2 mb-3">
                    <div className="flex items-center gap-2">
                      <Key className="h-4 w-4 text-indigo-400" />
                      <span className="font-bold text-sm text-foreground">{currentTlsStep.title}</span>
                    </div>
                    <div className="flex items-center gap-1.5">
                      <Button
                        size="xs"
                        variant="ghost"
                        disabled={tlsStepIndex <= 1}
                        onClick={() => setTlsStepIndex((p) => Math.max(1, p - 1))}
                        className="h-7 w-7 p-0"
                      >
                        <ChevronLeft className="h-4 w-4" />
                      </Button>
                      <span className="text-xs font-mono text-muted-foreground">{tlsStepIndex} / 6</span>
                      <Button
                        size="xs"
                        variant="ghost"
                        disabled={tlsStepIndex >= 6}
                        onClick={() => setTlsStepIndex((p) => Math.min(6, p + 1))}
                        className="h-7 w-7 p-0"
                      >
                        <ChevronRight className="h-4 w-4" />
                      </Button>
                    </div>
                  </div>

                  <div className="rounded-lg border border-indigo-500/20 bg-background/60 p-3 mb-3">
                    <span className="text-xs font-semibold text-indigo-300 block mb-1">Pedagogik Tushuntirish:</span>
                    <p className="text-xs text-muted-foreground leading-relaxed">{currentTlsStep.detailsUz}</p>
                  </div>

                  {/* Wire format details */}
                  <div className="rounded-lg border border-border/60 bg-black/40 p-3 font-mono text-xs">
                    <span className="text-[10px] uppercase tracking-wider text-slate-400 block mb-2 font-sans font-bold">
                      Tarmoqdagi Haqiqiy Baytlar & Parametrlar (Packet Wire Details):
                    </span>

                    <div className="flex flex-col gap-1.5 text-[11px]">
                      <div>
                        <span className="text-slate-400">Protokol:</span> <span className="text-emerald-400 font-bold">{currentTlsStep.wireDetails.protocol}</span>
                      </div>
                      {currentTlsStep.wireDetails.ciphers && (
                        <div>
                          <span className="text-slate-400">Shifrlash toʻplami:</span>{' '}
                          <span className="text-cyan-300">{currentTlsStep.wireDetails.ciphers.join(', ')}</span>
                        </div>
                      )}
                      {currentTlsStep.wireDetails.keyShareGroup && (
                        <div>
                          <span className="text-slate-400">ECDHE Guruhi:</span>{' '}
                          <span className="text-amber-300">{currentTlsStep.wireDetails.keyShareGroup}</span>
                        </div>
                      )}
                      {currentTlsStep.wireDetails.publicKeyHex && (
                        <div>
                          <span className="text-slate-400">Ochiq kalit (Public Key):</span>{' '}
                          <span className="text-purple-300 break-all">{currentTlsStep.wireDetails.publicKeyHex}</span>
                        </div>
                      )}
                      {currentTlsStep.wireDetails.sni && (
                        <div>
                          <span className="text-slate-400">SNI (Server Name):</span>{' '}
                          <span className="text-white">{currentTlsStep.wireDetails.sni}</span>
                        </div>
                      )}
                      {currentTlsStep.wireDetails.certificate && (
                        <div>
                          <span className="text-slate-400">Sertifikat:</span>{' '}
                          <span className="text-emerald-300">{currentTlsStep.wireDetails.certificate}</span>
                        </div>
                      )}
                      {currentTlsStep.wireDetails.issuer && (
                        <div>
                          <span className="text-slate-400">Emitent (CA):</span>{' '}
                          <span className="text-slate-200">{currentTlsStep.wireDetails.issuer}</span>
                        </div>
                      )}
                      {currentTlsStep.wireDetails.trafficSecret && (
                        <div>
                          <span className="text-slate-400">Maxfiy kalit hosilasi:</span>{' '}
                          <span className="text-rose-300">{currentTlsStep.wireDetails.trafficSecret}</span>
                        </div>
                      )}
                    </div>
                  </div>
                </div>

                <div className="mt-4 flex items-center justify-between text-xs text-muted-foreground border-t border-border/40 pt-3">
                  <span>ECDHE kalitlar har bir sessiyada yangi generatsiya qilinadi (Perfect Forward Secrecy)</span>
                  <Button
                    size="xs"
                    onClick={() => setTlsStepIndex((p) => (p >= 6 ? 1 : p + 1))}
                    className="h-7 bg-indigo-600 hover:bg-indigo-700 text-xs px-3"
                  >
                    <span>{tlsStepIndex >= 6 ? 'Boshiga qaytish' : 'Keyingi qadam'}</span>
                    <ArrowRight className="h-3 w-3 ml-1" />
                  </Button>
                </div>
              </div>
            </div>
          </div>
        )}

        {/* ==================== TAB 6: LIFE OF A PACKET (14-STEP TIMELINE) ==================== */}
        {activeTab === 'packet' && (
          <div className="flex flex-col gap-4 max-w-7xl mx-auto">
            {/* Timeline Controls & Progress Bar */}
            <div className="glass rounded-xl border border-border/60 p-4 bg-card/40">
              <div className="flex flex-col md:flex-row md:items-center justify-between gap-3 mb-3">
                <div>
                  <h2 className="text-sm font-bold text-foreground flex items-center gap-2">
                    <Activity className="h-4 w-4 text-emerald-400" />
                    <span>Life of a Packet: 14-Qadamli Toʻliq Sayr (L1–L7)</span>
                  </h2>
                  <p className="text-xs text-muted-foreground mt-0.5">
                    Brauzerda havolani bosgan lahzangizdan boshlab: ARP, LAN Switch, NAT, GPON, BGP Transit, Suvosti Kabeli, IXP, DC Edge, L4 Balancer, TLS Termination va Javob renderigacha.
                  </p>
                </div>

                {/* Player Controls */}
                <div className="flex items-center gap-2 shrink-0">
                  <Button
                    size="xs"
                    variant="outline"
                    onClick={() => {
                      setPacketStep(1)
                      setIsPlaying(false)
                    }}
                    className="h-8 px-2.5 text-xs"
                    title="Boshiga qaytarish"
                  >
                    <RotateCcw className="h-3.5 w-3.5" />
                  </Button>

                  <Button
                    size="xs"
                    variant="outline"
                    disabled={packetStep <= 1}
                    onClick={() => setPacketStep((p) => Math.max(1, p - 1))}
                    className="h-8 px-2.5 text-xs"
                  >
                    <ChevronLeft className="h-3.5 w-3.5" />
                  </Button>

                  <Button
                    size="sm"
                    onClick={() => setIsPlaying(!isPlaying)}
                    className={cn(
                      'h-8 px-3.5 gap-1.5 text-xs font-semibold text-white shadow-sm transition-all',
                      isPlaying ? 'bg-amber-600 hover:bg-amber-700' : 'bg-emerald-600 hover:bg-emerald-700'
                    )}
                  >
                    {isPlaying ? <Pause className="h-3.5 w-3.5 fill-current" /> : <Play className="h-3.5 w-3.5 fill-current" />}
                    <span>{isPlaying ? "To'xtatish" : 'Avtomatik Play'}</span>
                  </Button>

                  <Button
                    size="xs"
                    variant="outline"
                    disabled={packetStep >= 14}
                    onClick={() => setPacketStep((p) => Math.min(14, p + 1))}
                    className="h-8 px-2.5 text-xs"
                  >
                    <ChevronRight className="h-3.5 w-3.5" />
                  </Button>

                  <span className="text-xs font-mono font-bold text-foreground px-2">
                    {packetStep} / 14
                  </span>
                </div>
              </div>

              {/* Scrubbing Visual Step Bar */}
              <div className="flex items-center gap-1 overflow-x-auto py-1 no-scrollbar">
                {PACKET_JOURNEY_14_STEPS.map((step) => {
                  const isCurrent = step.step === packetStep
                  const isPassed = step.step < packetStep
                  return (
                    <button
                      key={step.step}
                      onClick={() => {
                        setPacketStep(step.step)
                        setIsPlaying(false)
                      }}
                      className={cn(
                        'flex-1 min-w-[28px] h-3 rounded-full transition-all cursor-pointer',
                        isCurrent
                          ? 'bg-emerald-400 shadow-sm shadow-emerald-400/50 scale-y-125'
                          : isPassed
                          ? 'bg-emerald-600/60'
                          : 'bg-muted/70 hover:bg-muted'
                      )}
                      title={`${step.step}. ${step.titleUz}`}
                    />
                  )
                })}
              </div>
            </div>

            {/* Active Step Hero View */}
            {(() => {
              const currentHop = PACKET_JOURNEY_14_STEPS[packetStep - 1] || PACKET_JOURNEY_14_STEPS[0]
              return (
                <div className="grid grid-cols-1 lg:grid-cols-3 gap-4">
                  {/* Left Hero Card */}
                  <div className="lg:col-span-2 glass rounded-xl border border-border/60 p-4 bg-card/40 flex flex-col justify-between">
                    <div>
                      <div className="flex flex-wrap items-center justify-between gap-2 border-b border-border/40 pb-2.5 mb-3">
                        <div className="flex items-center gap-2">
                          <Badge
                            className={cn(
                              'text-xs font-bold font-mono px-2 py-0.5',
                              currentHop.layer === 'L7'
                                ? 'bg-amber-500/20 text-amber-300 border-amber-500/40'
                                : currentHop.layer === 'L4'
                                ? 'bg-purple-500/20 text-purple-300 border-purple-500/40'
                                : currentHop.layer === 'L3'
                                ? 'bg-sky-500/20 text-sky-300 border-sky-500/40'
                                : currentHop.layer === 'L2'
                                ? 'bg-emerald-500/20 text-emerald-300 border-emerald-500/40'
                                : 'bg-slate-500/20 text-slate-300 border-slate-500/40'
                            )}
                          >
                            {currentHop.layer} Layer
                          </Badge>
                          <h3 className="text-sm font-bold text-foreground">{currentHop.titleUz}</h3>
                        </div>

                        <div className="flex items-center gap-2 font-mono text-xs">
                          <span className="text-muted-foreground">{currentHop.location}</span>
                          <span className="text-emerald-400 font-bold">+{currentHop.delayMs} ms</span>
                        </div>
                      </div>

                      <div className="rounded-lg border border-border/50 bg-background/60 p-3 mb-3">
                        <span className="text-xs font-semibold text-emerald-400 block mb-1">Amaliy Tafsilot:</span>
                        <p className="text-xs text-muted-foreground leading-relaxed">{currentHop.explanationUz}</p>
                      </div>

                      {/* Packet Headers Inspector */}
                      <div className="rounded-lg border border-border/60 bg-black/40 p-3 font-mono text-xs">
                        <div className="flex items-center justify-between text-[10px] text-slate-400 font-sans font-bold uppercase tracking-wider mb-2">
                          <span>Paket Sarlavhalari (Packet Headers & Wire View)</span>
                          <span className="text-indigo-400">{currentHop.protocol}</span>
                        </div>

                        <div className="grid grid-cols-1 sm:grid-cols-2 gap-2 text-[11px] mb-2.5">
                          {Object.entries(currentHop.headers).map(([k, v]) => (
                            <div key={k} className="flex items-center justify-between border-b border-white/5 pb-1">
                              <span className="text-slate-400">{k}:</span>
                              <span className="text-emerald-300 font-semibold">{v}</span>
                            </div>
                          ))}
                        </div>

                        <div className="text-[10px] text-slate-400 font-sans font-bold uppercase tracking-wider mb-1">
                          Yuklama (Payload Snippet):
                        </div>
                        <div className="rounded bg-black/60 p-2 text-indigo-300 font-mono text-[11px] break-all">
                          {currentHop.payloadSnippet}
                        </div>
                      </div>
                    </div>

                    <div className="mt-4 flex items-center justify-between border-t border-border/40 pt-3 text-xs">
                      <span className="text-muted-foreground">
                        Bosqich {packetStep} / 14: {currentHop.subtitleUz}
                      </span>
                      <div className="flex items-center gap-1.5">
                        <Button
                          size="xs"
                          variant="outline"
                          disabled={packetStep <= 1}
                          onClick={() => setPacketStep((p) => Math.max(1, p - 1))}
                          className="h-7 px-2.5 text-xs"
                        >
                          Oldingisi
                        </Button>
                        <Button
                          size="xs"
                          disabled={packetStep >= 14}
                          onClick={() => setPacketStep((p) => Math.min(14, p + 1))}
                          className="h-7 bg-emerald-600 hover:bg-emerald-700 text-xs px-2.5 text-white"
                        >
                          Keyingisi
                        </Button>
                      </div>
                    </div>
                  </div>

                  {/* Right Quick Jump List */}
                  <div className="glass rounded-xl border border-border/60 p-3 bg-card/40 flex flex-col gap-1 max-h-[500px] overflow-y-auto">
                    <span className="text-[10px] uppercase font-bold tracking-wider text-muted-foreground px-2 py-1">
                      14 Bosqich Navigatsiyasi
                    </span>
                    {PACKET_JOURNEY_14_STEPS.map((h) => {
                      const isActive = h.step === packetStep
                      return (
                        <button
                          key={h.step}
                          onClick={() => {
                            setPacketStep(h.step)
                            setIsPlaying(false)
                          }}
                          className={cn(
                            'flex items-center justify-between p-2 rounded-lg text-left text-xs transition-all cursor-pointer',
                            isActive
                              ? 'bg-emerald-500/15 border border-emerald-500/50 text-foreground font-bold'
                              : 'hover:bg-muted/50 text-muted-foreground'
                          )}
                        >
                          <div className="flex items-center gap-2 truncate">
                            <span className="font-mono text-[10px] text-slate-400">#{h.step}</span>
                            <span className="truncate">{h.titleUz.split('(')[0]}</span>
                          </div>
                          <Badge variant="outline" className="text-[9px] font-mono shrink-0">
                            {h.layer}
                          </Badge>
                        </button>
                      )
                    })}
                  </div>
                </div>
              )
            })()}
          </div>
        )}
      </div>
    </div>
  )

  if (win) {
    return (
      <WindowFrame win={win} title="Global Internet Observatory & Architecture Studio">
        {content}
      </WindowFrame>
    )
  }

  return content
}
