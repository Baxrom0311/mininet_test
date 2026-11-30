import { useMemo, useState } from 'react'
import {
  ArrowRight,
  Binary,
  Check,
  Copy,
  FileCode2,
  FileSpreadsheet,
  Layers,
  Network,
  Plus,
  Sliders,
  Sparkles,
  Trash2,
  Wand2,
  Zap,
} from 'lucide-react'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Card } from '@/components/ui/card'
import { Dialog } from '@/components/ui/dialog'
import { toast } from '@/components/ui/toast'
import { api, formatApiError } from '@/lib/api'
import {
  calculateVlsmClient,
  generateCiscoConfig,
  generateCsv,
  suggestSubnetsFromProject,
  SUBNET_PALETTE,
  type SubnetRequirement,
} from '@/lib/ipam'
import { mutate, useStore, type Win } from '@/lib/store'
import { cn } from '@/lib/utils'
import { WindowFrame } from './WindowFrame'

const CIDR_PRESETS = [
  '10.0.0.0/16',
  '172.16.0.0/16',
  '192.168.1.0/24',
  '192.168.0.0/23',
  '10.100.0.0/20',
]

const TEMPLATE_PRESETS: Record<string, { label: string; root: string; subnets: Omit<SubnetRequirement, 'id'>[] }> = {
  campus: {
    label: 'Korporativ Shaharcha (HQ Campus)',
    root: '10.0.0.0/16',
    subnets: [
      { name: 'IT_Operations', hosts: 120, description: 'Serverlar va IT bo‘limi', color: '#3b82f6' },
      { name: 'Finance_HR', hosts: 50, description: 'Moliya va kadrlar', color: '#10b981' },
      { name: 'Sales_Marketing', hosts: 30, description: 'Sotuvlar va marketing', color: '#8b5cf6' },
      { name: 'VoIP_Phones', hosts: 60, description: 'IP telefoniya va QoS', color: '#06b6d4' },
      { name: 'Guest_WiFi', hosts: 100, description: 'Mehmonlar simsiz tarmog‘i', color: '#f59e0b' },
      { name: 'WAN_ISP_Primary', hosts: 2, description: 'Asosiy internet kanali (P2P)', color: '#ec4899' },
      { name: 'WAN_Branch_Office', hosts: 2, description: 'Filial bilan bog‘lanish (P2P)', color: '#f97316' },
    ],
  },
  branch: {
    label: 'Kichik Filial (Branch Office)',
    root: '192.168.10.0/24',
    subnets: [
      { name: 'LAN_Office', hosts: 55, description: 'Ishchi kompyuterlar', color: '#3b82f6' },
      { name: 'LAN_Security_CCTV', hosts: 20, description: 'Videokuzatuv kameralari', color: '#10b981' },
      { name: 'Management', hosts: 10, description: 'Switch va AP boshqaruvi', color: '#8b5cf6' },
      { name: 'WAN_Link', hosts: 2, description: 'Bosh ofisga VPN router', color: '#f59e0b' },
    ],
  },
  datacenter: {
    label: 'Ma‘lumotlar Markazi (DC Pod)',
    root: '10.20.0.0/20',
    subnets: [
      { name: 'Web_Frontend_Tier', hosts: 240, description: 'K8s Ingress & Web podlari', color: '#3b82f6' },
      { name: 'App_Business_Logic', hosts: 120, description: 'Mikroservislar tarmog‘i', color: '#10b981' },
      { name: 'DB_Cluster_Internal', hosts: 60, description: 'PostgreSQL & Redis klasteri', color: '#8b5cf6' },
      { name: 'Storage_iSCSI_NFS', hosts: 28, description: 'SAN va saqlash qurilmalari', color: '#f59e0b' },
      { name: 'Out_of_Band_Mgmt', hosts: 14, description: 'IPMI, iLO va konsol', color: '#06b6d4' },
      { name: 'Spine_Leaf_Interconnect', hosts: 2, description: 'CLOS Fabric P2P', color: '#ec4899' },
    ],
  },
}

export function SubnetPlannerStudio({ win }: { win?: Win }) {
  const project = useStore((s) => s.project)
  const [rootCidr, setRootCidr] = useState<string>('10.0.0.0/16')
  const [requirements, setRequirements] = useState<SubnetRequirement[]>([
    { id: 'req-1', name: 'IT_Department', hosts: 120, color: '#3b82f6' },
    { id: 'req-2', name: 'HR_Staff', hosts: 50, color: '#10b981' },
    { id: 'req-3', name: 'WAN_Link', hosts: 2, color: '#f59e0b' },
  ])
  const [selectedSubnetIndex, setSelectedSubnetIndex] = useState<number | null>(null)
  const [ciscoModalOpen, setCiscoModalOpen] = useState(false)
  const [ciscoCode, setCiscoCode] = useState('')
  const [copiedCode, setCopiedCode] = useState(false)
  const [applying, setApplying] = useState(false)

  // Qurilmalar ro'yxatini loyihadan olamiz (Select menyusi uchun)
  const deviceOptions = useMemo(() => {
    const devs = project.devices || {}
    return Object.entries(devs).map(([name, d]) => ({
      name,
      type: d.type,
      interfaces: Object.keys(d.config?.interfaces || {}),
    }))
  }, [project])

  // VLSM hisobi (real-time kalkulyatsiya)
  const { plan, error } = useMemo(() => {
    try {
      const res = calculateVlsmClient(rootCidr, requirements)
      return { plan: res, error: null }
    } catch (err: any) {
      return { plan: null, error: err.message || 'Hisoblashda xatolik' }
    }
  }, [rootCidr, requirements])

  // Talab qo'shish
  const addRequirement = () => {
    const id = `req-${Date.now()}`
    const nextIdx = requirements.length
    const nextColor = SUBNET_PALETTE[nextIdx % SUBNET_PALETTE.length]
    setRequirements([
      ...requirements,
      {
        id,
        name: `Subnet_${nextIdx + 1}`,
        hosts: 30,
        color: nextColor,
      },
    ])
  }

  // Talabni o'chirish
  const removeRequirement = (id: string) => {
    setRequirements(requirements.filter((r) => r.id !== id))
    setSelectedSubnetIndex(null)
  }

  // Talabni yangilash
  const updateRequirement = (id: string, patch: Partial<SubnetRequirement>) => {
    setRequirements(requirements.map((r) => (r.id === id ? { ...r, ...patch } : r)))
  }

  // Kanvasdan avtomatik aniqlash
  const handleAutoDetect = () => {
    const detected = suggestSubnetsFromProject(project)
    if (detected.length > 0) {
      setRequirements(detected)
      toast(`Kanvasdan ${detected.length} ta subnet talabi aniqlandi!`, 'info')
    } else {
      toast("Kanvasda ulangan qurilmalar topilmadi, standart shablon yuklandi", 'info')
    }
  }

  // Shablonni yuklash
  const loadPreset = (key: string) => {
    const tpl = TEMPLATE_PRESETS[key]
    if (!tpl) return
    setRootCidr(tpl.root)
    setRequirements(
      tpl.subnets.map((s, idx) => ({
        ...s,
        id: `tpl-${idx}-${Date.now()}`,
      }))
    )
    toast(`"${tpl.label}" shabloni yuklandi`, 'info')
  }

  // Kanvasga qo'llash ("Apply to Canvas")
  const handleApplyToCanvas = async () => {
    if (!plan || plan.subnets.length === 0) {
      toast("Qo'llash uchun kamida bitta to'g'ri hisoblangan subnet bo'lishi kerak", 'warn')
      return
    }

    setApplying(true)
    try {
      // 1. Backend REST API ga yuboramiz
      let updatedProject = null
      let appliedCount = 0
      try {
        const res = await api.post<{ status: string; project: any; applied_count: number; changes: any[] }>(
          '/api/ipam/vlsm/apply',
          {
            project,
            allocations: plan.subnets,
          }
        )
        if (res && res.project) {
          updatedProject = res.project
          appliedCount = res.applied_count
        }
      } catch (err) {
        // Agar backend offline bo'lsa ham frontend doirasida qo'llaymiz
      }

      // 2. Loyiha modelini mutate orqali yangilaymiz
      mutate((p) => {
        if (updatedProject && updatedProject.devices) {
          p.devices = updatedProject.devices
        } else {
          // Fallback lokal biriktirish
          for (const sub of plan.subnets) {
            if (sub.device && p.devices[sub.device]) {
              const dev = p.devices[sub.device]
              const cfg = dev.config || (dev.config = {})
              const ifaces = cfg.interfaces || (cfg.interfaces = {})
              const ifName = sub.interface || Object.keys(ifaces)[0] || `${sub.device}-eth1`
              if (!ifaces[ifName]) ifaces[ifName] = {}
              ifaces[ifName].ip = `${sub.gateway}/${sub.prefix_len}`
              if (['host', 'laptop', 'workstation', 'tablet', 'server', 'iot', 'ipphone', 'smartphone'].includes(dev.type)) {
                cfg.gateway = sub.gateway
              }
              appliedCount++
            }
          }
        }
      })

      toast(`IP reja muvaffaqiyatli qo'llandi! (${appliedCount} ta sozlama yangilandi)`, 'info')
    } catch (err: unknown) {
      toast(`Qo'llashda xatolik: ${formatApiError(err)}`, 'error')
    } finally {
      setApplying(false)
    }
  }

  // Cisco IOS skriptini ochish
  const handleOpenCisco = () => {
    if (!plan) return
    const code = generateCiscoConfig(plan.subnets)
    setCiscoCode(code)
    setCiscoModalOpen(true)
    setCopiedCode(false)
  }

  // Nusxalash
  const handleCopyCode = () => {
    navigator.clipboard.writeText(ciscoCode)
    setCopiedCode(true)
    toast("Cisco IOS konfiguratsiyasi clipboardga nusxalandi!", 'info')
    setTimeout(() => setCopiedCode(false), 2000)
  }

  // CSV yuklab olish
  const handleDownloadCsv = () => {
    if (!plan) return
    const csvContent = generateCsv(plan.subnets)
    const blob = new Blob([csvContent], { type: 'text/csv;charset=utf-8;' })
    const url = URL.createObjectURL(blob)
    const link = document.createElement('a')
    link.href = url
    link.setAttribute('download', `vlsm_ip_plan_${rootCidr.replace('/', '_')}.csv`)
    document.body.appendChild(link)
    link.click()
    document.body.removeChild(link)
    toast("CSV reja muvaffaqiyatli yuklab olindi", 'info')
  }

  const bodyContent = (
    <div className="flex h-full min-h-0 flex-1 flex-col overflow-hidden bg-background text-foreground">
      {/* Yuqori boshqaruv paneli */}
      <div className="flex flex-wrap items-center justify-between gap-3 border-b border-border/50 px-4 py-3 bg-card/40 shrink-0">
        <div className="flex flex-wrap items-center gap-3">
          <div className="flex items-center gap-2">
            <span className="text-xs font-semibold text-muted-foreground">Bosh Tarmoq (Root CIDR):</span>
            <input
              type="text"
              value={rootCidr}
              onChange={(e) => setRootCidr(e.target.value)}
              className="h-8 w-36 rounded-md border border-input bg-background/80 px-2.5 text-xs font-mono font-bold shadow-sm focus:border-primary focus:outline-none focus:ring-1 focus:ring-primary"
              placeholder="10.0.0.0/16"
            />
          </div>

          <div className="flex items-center gap-1.5">
            {CIDR_PRESETS.map((p) => (
              <button
                key={p}
                onClick={() => setRootCidr(p)}
                className={cn(
                  'rounded px-2 py-0.5 text-[11px] font-mono transition-all',
                  rootCidr === p
                    ? 'bg-primary text-primary-foreground font-semibold shadow-xs'
                    : 'bg-muted/60 text-muted-foreground hover:bg-muted hover:text-foreground'
                )}
              >
                {p}
              </button>
            ))}
          </div>
        </div>

        <div className="flex items-center gap-2">
          {/* Shablonlar dropdown */}
          <div className="flex items-center gap-1">
            <Button
              variant="outline"
              size="sm"
              onClick={handleAutoDetect}
              className="h-8 gap-1.5 text-xs font-medium"
              title="Kanvasdagi kabellar va routerlarni tahlil qilib talablarni avtomatik tuzadi"
            >
              <Wand2 className="h-3.5 w-3.5 text-amber-400" />
              Kanvasdan aniqlash
            </Button>

            <Button
              variant="outline"
              size="sm"
              onClick={() => loadPreset('campus')}
              className="h-8 gap-1.5 text-xs font-medium hidden sm:flex"
            >
              <Sparkles className="h-3.5 w-3.5 text-cyan-400" />
              HQ Campus
            </Button>

            <Button
              variant="outline"
              size="sm"
              onClick={() => loadPreset('datacenter')}
              className="h-8 gap-1.5 text-xs font-medium hidden md:flex"
            >
              <Layers className="h-3.5 w-3.5 text-purple-400" />
              Datacenter
            </Button>
          </div>

          <div className="h-4 w-px bg-border/60 mx-1" />

          {/* Eksport va Qo'llash tugmalari */}
          <Button
            variant="outline"
            size="sm"
            onClick={handleOpenCisco}
            disabled={!plan || plan.subnets.length === 0}
            className="h-8 gap-1.5 text-xs font-medium"
          >
            <FileCode2 className="h-3.5 w-3.5 text-blue-400" />
            Cisco IOS
          </Button>

          <Button
            variant="outline"
            size="sm"
            onClick={handleDownloadCsv}
            disabled={!plan || plan.subnets.length === 0}
            className="h-8 gap-1.5 text-xs font-medium"
          >
            <FileSpreadsheet className="h-3.5 w-3.5 text-emerald-400" />
            CSV
          </Button>

          <Button
            size="sm"
            onClick={handleApplyToCanvas}
            disabled={applying || !plan || plan.subnets.length === 0}
            className="h-8 gap-1.5 text-xs font-semibold bg-emerald-600 hover:bg-emerald-500 text-white shadow-sm"
          >
            <Zap className={cn('h-3.5 w-3.5', applying && 'animate-spin')} />
            Kanvasga qo‘llash
          </Button>
        </div>
      </div>

      {/* Xatolik xabari (agar sig'im yetmasa yoki noto'g'ri CIDR bo'lsa) */}
      {error && (
        <div className="bg-destructive/15 border-b border-destructive/30 px-4 py-2 text-xs text-destructive font-medium flex items-center gap-2">
          <span className="h-2 w-2 rounded-full bg-destructive shrink-0 animate-pulse" />
          {error}
        </div>
      )}

      {/* Asosiy kontent maydoni (Diagramma + Jadval + Talablar) */}
      <div className="flex flex-1 min-h-0 flex-col overflow-y-auto p-4 gap-4">
        {/* 1. Manzil maydonining bandlik diagrammasi (Utilization Bar) va Stat Kartalari */}
        {plan && (
          <div className="flex flex-col gap-3">
            {/* Stat Kartalari */}
            <div className="grid grid-cols-2 sm:grid-cols-3 lg:grid-cols-6 gap-2.5">
              <Card className="p-3 bg-card/60 backdrop-blur-xs flex flex-col justify-between">
                <span className="text-[11px] text-muted-foreground uppercase font-medium">Bosh Tarmoq</span>
                <span className="text-base font-bold font-mono text-foreground mt-1">{plan.root_cidr}</span>
                <span className="text-[10px] text-muted-foreground">Maska: {plan.root_netmask}</span>
              </Card>

              <Card className="p-3 bg-card/60 backdrop-blur-xs flex flex-col justify-between">
                <span className="text-[11px] text-muted-foreground uppercase font-medium">Jami Manzillar</span>
                <span className="text-base font-bold font-mono text-cyan-400 mt-1">
                  {plan.total_addresses.toLocaleString()}
                </span>
                <span className="text-[10px] text-muted-foreground">2^{32 - plan.root_prefix_len} IP manzil</span>
              </Card>

              <Card className="p-3 bg-card/60 backdrop-blur-xs flex flex-col justify-between">
                <span className="text-[11px] text-muted-foreground uppercase font-medium">Ajratilgan IPlar</span>
                <div className="flex items-baseline gap-1.5 mt-1">
                  <span className="text-base font-bold font-mono text-emerald-400">
                    {plan.allocated_addresses.toLocaleString()}
                  </span>
                  <Badge variant="outline" className="text-[10px] px-1 py-0 border-emerald-500/40 text-emerald-400">
                    {plan.overall_utilization_pct}%
                  </Badge>
                </div>
                <span className="text-[10px] text-muted-foreground">Bo‘sh: {plan.free_addresses.toLocaleString()} IP</span>
              </Card>

              <Card className="p-3 bg-card/60 backdrop-blur-xs flex flex-col justify-between">
                <span className="text-[11px] text-muted-foreground uppercase font-medium">Talab Qilingan Hostlar</span>
                <span className="text-base font-bold font-mono text-foreground mt-1">
                  {plan.total_requested_hosts.toLocaleString()}
                </span>
                <span className="text-[10px] text-muted-foreground">Foydali sig‘im: {plan.total_usable_hosts}</span>
              </Card>

              <Card className="p-3 bg-card/60 backdrop-blur-xs flex flex-col justify-between">
                <span className="text-[11px] text-muted-foreground uppercase font-medium">Host Foydalilik (Eff.)</span>
                <span className="text-base font-bold font-mono text-purple-400 mt-1">
                  {plan.host_efficiency_pct}%
                </span>
                <span className="text-[10px] text-muted-foreground">Isrof: {plan.total_usable_hosts - plan.total_requested_hosts} host</span>
              </Card>

              <Card className="p-3 bg-card/60 backdrop-blur-xs flex flex-col justify-between">
                <span className="text-[11px] text-muted-foreground uppercase font-medium">Subnetlar Soni</span>
                <span className="text-base font-bold font-mono text-amber-400 mt-1">{plan.subnets.length}</span>
                <span className="text-[10px] text-muted-foreground">Bo‘sh bloklar: {plan.free_blocks.length} ta</span>
              </Card>
            </div>

            {/* Manzil maydonining bandlik diagrammasi (Visual Strip Utilization Bar) */}
            <div className="rounded-xl border border-border/60 bg-card/40 p-3.5 backdrop-blur-xs flex flex-col gap-2">
              <div className="flex items-center justify-between text-xs">
                <div className="flex items-center gap-2 font-medium">
                  <Binary className="h-4 w-4 text-primary" />
                  <span>Manzil Maydoni Taqsimoti (Address Space Allocation Bar)</span>
                </div>
                <span className="text-[11px] font-mono text-muted-foreground">
                  Band: <b className="text-emerald-400">{plan.allocated_addresses}</b> / {plan.total_addresses} IP ({plan.overall_utilization_pct}%)
                </span>
              </div>

              {/* Segmentli chiziq (Segmented Bar) */}
              <div className="relative flex h-8 w-full overflow-hidden rounded-lg border border-border/80 bg-muted/40 p-0.5 shadow-inner">
                {plan.subnets.map((sub, idx) => {
                  const widthPercent = (sub.allocated_size / plan.total_addresses) * 100
                  // Ko'rinish uchun minimal foiz beramiz (masalan 2 hostli /30 ko'rinishi uchun)
                  const displayWidth = Math.max(widthPercent, 1.2)
                  const isSelected = selectedSubnetIndex === idx

                  return (
                    <div
                      key={idx}
                      onClick={() => setSelectedSubnetIndex(isSelected ? null : idx)}
                      style={{
                        width: `${displayWidth}%`,
                        backgroundColor: sub.color,
                      }}
                      className={cn(
                        'group relative h-full cursor-pointer transition-all hover:brightness-110 flex items-center justify-center text-[10px] font-mono font-bold text-white shadow-xs',
                        isSelected && 'ring-2 ring-white ring-offset-1 z-10 brightness-125'
                      )}
                      title={`${sub.name}: ${sub.cidr} (${sub.requested_hosts} hosts req, ${sub.allocated_size} size, ${sub.utilization_pct}% util)`}
                    >
                      {displayWidth > 5 && (
                        <span className="truncate px-1 drop-shadow-xs">
                          {sub.name}
                        </span>
                      )}
                    </div>
                  )
                })}

                {/* Bo'sh qolgan qism */}
                {plan.free_addresses > 0 && (
                  <div
                    style={{
                      width: `${Math.max(0, (plan.free_addresses / plan.total_addresses) * 100)}%`,
                    }}
                    className="h-full flex-1 bg-[repeating-linear-gradient(45deg,rgba(255,255,255,0.03),rgba(255,255,255,0.03)_6px,transparent_6px,transparent_12px)] flex items-center justify-center text-[10px] font-mono text-muted-foreground"
                    title={`Bo'sh joy: ${plan.free_addresses.toLocaleString()} IP manzil`}
                  >
                    <span className="truncate px-1 opacity-60">Bo‘sh ({plan.free_addresses})</span>
                  </div>
                )}
              </div>

              {/* Tanlangan subnet haqida qisqacha ko'rsatkich */}
              {selectedSubnetIndex !== null && plan.subnets[selectedSubnetIndex] && (
                <div className="mt-1 flex flex-wrap items-center justify-between rounded-lg border border-primary/30 bg-primary/10 px-3 py-1.5 text-xs animate-in fade-in-0 duration-150">
                  <div className="flex items-center gap-2">
                    <span
                      className="h-3 w-3 rounded-full shrink-0"
                      style={{ backgroundColor: plan.subnets[selectedSubnetIndex].color }}
                    />
                    <span className="font-bold text-foreground">
                      {plan.subnets[selectedSubnetIndex].name}
                    </span>
                    <Badge variant="outline" className="font-mono text-[10px]">
                      {plan.subnets[selectedSubnetIndex].cidr}
                    </Badge>
                  </div>
                  <div className="flex items-center gap-4 text-[11px] font-mono text-muted-foreground">
                    <span>Maska: <b className="text-foreground">{plan.subnets[selectedSubnetIndex].netmask}</b></span>
                    <span>Diapazon: <b className="text-foreground">{plan.subnets[selectedSubnetIndex].first_usable} - {plan.subnets[selectedSubnetIndex].last_usable}</b></span>
                    <span>Gateway: <b className="text-emerald-400">{plan.subnets[selectedSubnetIndex].gateway}</b></span>
                    <span>Sig‘im: <b className="text-foreground">{plan.subnets[selectedSubnetIndex].requested_hosts} / {plan.subnets[selectedSubnetIndex].usable_hosts}</b> ({plan.subnets[selectedSubnetIndex].utilization_pct}%)</span>
                  </div>
                </div>
              )}
            </div>
          </div>
        )}

        {/* 2. Ikki ustunli blok: Subnet Talablari (Chap) va VLSM Hisoblangan Reja Jadvali (O'ng) */}
        <div className="grid grid-cols-1 xl:grid-cols-12 gap-4">
          {/* Chap ustun: Subnet Talablari (Requirements Config) */}
          <div className="xl:col-span-5 flex flex-col gap-3 rounded-xl border border-border/60 bg-card/30 p-3.5 backdrop-blur-xs">
            <div className="flex items-center justify-between">
              <div className="flex items-center gap-2">
                <Sliders className="h-4 w-4 text-primary" />
                <span className="text-xs font-semibold">Subnet Talablari (Subnet Requirements)</span>
                <Badge variant="secondary" className="text-[10px] px-1.5 py-0">
                  {requirements.length} ta
                </Badge>
              </div>

              <Button
                variant="outline"
                size="sm"
                onClick={addRequirement}
                className="h-7 gap-1 text-xs"
              >
                <Plus className="h-3.5 w-3.5 text-primary" />
                Talab Qo‘shish
              </Button>
            </div>

            {/* Talablar ro'yxati */}
            <div className="flex flex-col gap-2 max-h-[480px] overflow-y-auto pr-1">
              {requirements.map((req, idx) => (
                <div
                  key={req.id}
                  className="flex flex-col gap-1.5 rounded-lg border border-border/50 bg-background/60 p-2.5 transition-all hover:border-border"
                >
                  <div className="flex items-center gap-2">
                    <input
                      type="color"
                      value={req.color || SUBNET_PALETTE[idx % SUBNET_PALETTE.length]}
                      onChange={(e) => updateRequirement(req.id, { color: e.target.value })}
                      className="h-6 w-6 rounded border-0 bg-transparent cursor-pointer shrink-0"
                      title="Subnet rangi"
                    />

                    <input
                      type="text"
                      value={req.name}
                      onChange={(e) => updateRequirement(req.id, { name: e.target.value })}
                      placeholder="Subnet nomi"
                      className="h-7 flex-1 rounded border border-input bg-background px-2 text-xs font-semibold focus:outline-none focus:ring-1 focus:ring-primary"
                    />

                    <div className="flex items-center gap-1 shrink-0">
                      <span className="text-[10px] text-muted-foreground">Host:</span>
                      <input
                        type="number"
                        min="1"
                        max="65534"
                        value={req.hosts}
                        onChange={(e) => updateRequirement(req.id, { hosts: parseInt(e.target.value, 10) || 1 })}
                        className="h-7 w-20 rounded border border-input bg-background px-2 text-xs font-mono font-bold text-center focus:outline-none focus:ring-1 focus:ring-primary"
                      />
                    </div>

                    <button
                      onClick={() => removeRequirement(req.id)}
                      className="h-7 w-7 rounded flex items-center justify-center text-muted-foreground hover:bg-destructive/10 hover:text-destructive transition-colors shrink-0"
                      title="O‘chirish"
                    >
                      <Trash2 className="h-3.5 w-3.5" />
                    </button>
                  </div>

                  {/* Bog'lash parametrlari (Qurilma, Interfeys, VLAN) */}
                  <div className="flex flex-wrap items-center gap-2 pt-1 border-t border-border/30 text-[11px]">
                    <div className="flex items-center gap-1">
                      <span className="text-muted-foreground">Qurilma:</span>
                      <select
                        value={req.device || ''}
                        onChange={(e) => {
                          const dev = e.target.value
                          const matched = deviceOptions.find((d) => d.name === dev)
                          const firstIf = matched?.interfaces?.[0] || ''
                          updateRequirement(req.id, { device: dev, interface: firstIf })
                        }}
                        className="h-6 rounded border border-input bg-background/80 px-1 text-[11px] focus:outline-none"
                      >
                        <option value="">(Belgilanmagan)</option>
                        {deviceOptions.map((d) => (
                          <option key={d.name} value={d.name}>
                            {d.name} ({d.type})
                          </option>
                        ))}
                      </select>
                    </div>

                    {req.device && (
                      <div className="flex items-center gap-1">
                        <span className="text-muted-foreground">Port:</span>
                        <select
                          value={req.interface || ''}
                          onChange={(e) => updateRequirement(req.id, { interface: e.target.value })}
                          className="h-6 rounded border border-input bg-background/80 px-1 text-[11px] font-mono focus:outline-none"
                        >
                          <option value="">(Avto)</option>
                          {deviceOptions
                            .find((d) => d.name === req.device)
                            ?.interfaces.map((ifn) => (
                              <option key={ifn} value={ifn}>
                                {ifn}
                              </option>
                            ))}
                        </select>
                      </div>
                    )}

                    <div className="flex items-center gap-1 ml-auto">
                      <span className="text-muted-foreground">VLAN:</span>
                      <input
                        type="number"
                        min="1"
                        max="4094"
                        value={req.vlan || ''}
                        onChange={(e) => updateRequirement(req.id, { vlan: parseInt(e.target.value, 10) || undefined })}
                        placeholder="Tag"
                        className="h-6 w-12 rounded border border-input bg-background px-1 text-[11px] font-mono text-center focus:outline-none"
                      />
                    </div>
                  </div>
                </div>
              ))}
            </div>
          </div>

          {/* O'ng ustun: Hisoblangan VLSM Taqsimot Jadvali */}
          <div className="xl:col-span-7 flex flex-col gap-3 rounded-xl border border-border/60 bg-card/30 p-3.5 backdrop-blur-xs">
            <div className="flex items-center justify-between">
              <div className="flex items-center gap-2">
                <Network className="h-4 w-4 text-emerald-400" />
                <span className="text-xs font-semibold">Hisoblangan VLSM Subnetlar Jadvali</span>
              </div>
              <span className="text-[11px] text-muted-foreground">
                Optimal tartib: eng katta host talabidan boshlab
              </span>
            </div>

            {/* Subnetlar jadvali */}
            <div className="overflow-x-auto rounded-lg border border-border/60">
              <table className="w-full border-collapse text-left text-xs">
                <thead>
                  <tr className="border-b border-border/60 bg-muted/30 text-[11px] text-muted-foreground">
                    <th className="py-2 px-2.5">Subnet Nomi</th>
                    <th className="py-2 px-2">CIDR Blok</th>
                    <th className="py-2 px-2">Maska</th>
                    <th className="py-2 px-2">Foydali Diapazon</th>
                    <th className="py-2 px-2">Gateway</th>
                    <th className="py-2 px-2 text-center">Talab / Sig‘im</th>
                    <th className="py-2 px-2 text-right">Foydalilik</th>
                  </tr>
                </thead>
                <tbody className="divide-y divide-border/30 font-mono text-[11px]">
                  {plan?.subnets.map((sub, idx) => {
                    const isSelected = selectedSubnetIndex === idx
                    return (
                      <tr
                        key={idx}
                        onClick={() => setSelectedSubnetIndex(isSelected ? null : idx)}
                        className={cn(
                          'cursor-pointer transition-colors hover:bg-muted/40',
                          isSelected && 'bg-primary/10 font-medium'
                        )}
                      >
                        <td className="py-2 px-2.5 font-sans font-bold flex items-center gap-2">
                          <span
                            className="h-2.5 w-2.5 rounded-full shrink-0 shadow-xs"
                            style={{ backgroundColor: sub.color }}
                          />
                          <span className="text-foreground">{sub.name}</span>
                          {sub.vlan && (
                            <Badge variant="outline" className="text-[9px] px-1 py-0 border-purple-500/40 text-purple-400 font-mono">
                              VLAN {sub.vlan}
                            </Badge>
                          )}
                        </td>
                        <td className="py-2 px-2 font-bold text-foreground">
                          {sub.cidr}
                        </td>
                        <td className="py-2 px-2 text-muted-foreground">
                          {sub.netmask}
                        </td>
                        <td className="py-2 px-2 text-muted-foreground">
                          {sub.first_usable} <ArrowRight className="inline h-2.5 w-2.5 text-muted-foreground mx-0.5" /> {sub.last_usable}
                        </td>
                        <td className="py-2 px-2 text-emerald-400 font-semibold">
                          {sub.gateway}
                        </td>
                        <td className="py-2 px-2 text-center text-foreground">
                          <b>{sub.requested_hosts}</b> / {sub.usable_hosts}
                        </td>
                        <td className="py-2 px-2 text-right">
                          <Badge
                            variant="outline"
                            className={cn(
                              'text-[10px] px-1.5 py-0 font-mono',
                              sub.utilization_pct >= 85
                                ? 'border-emerald-500/40 text-emerald-400'
                                : sub.utilization_pct >= 60
                                ? 'border-blue-500/40 text-blue-400'
                                : 'border-amber-500/40 text-amber-400'
                            )}
                          >
                            {sub.utilization_pct}%
                          </Badge>
                        </td>
                      </tr>
                    )
                  })}

                  {/* Bo'sh bloklar bo'lsa, qisqacha ko'rsatamiz */}
                  {plan && plan.free_blocks.length > 0 && (
                    <tr className="bg-muted/10 italic text-muted-foreground">
                      <td colSpan={7} className="py-2 px-2.5 text-[10px]">
                        + {plan.free_blocks.length} ta bo‘sh CIDR blok ({plan.free_addresses.toLocaleString()} IP):{' '}
                        {plan.free_blocks.slice(0, 3).map((fb) => fb.cidr).join(', ')}
                        {plan.free_blocks.length > 3 && '...'}
                      </td>
                    </tr>
                  )}
                </tbody>
              </table>
            </div>
          </div>
        </div>
      </div>

      {/* Cisco IOS Modal / Dialog */}
      <Dialog
        open={ciscoModalOpen}
        onOpenChange={setCiscoModalOpen}
        title={
          <div className="flex items-center gap-2">
            <FileCode2 className="h-5 w-5 text-blue-400" />
            <span>Cisco IOS Interface Konfiguratsiyasi</span>
          </div>
        }
        description="Router va switch interfeyslariga IP manzillarni biriktirish uchun Cisco IOS CLI skripti"
        className="w-[min(720px,94vw)]"
        footer={
          <div className="flex items-center justify-between w-full">
            <span className="text-[11px] text-muted-foreground font-mono">
              {plan?.subnets.length} ta interfeys konfiguratsiyasi
            </span>
            <div className="flex items-center gap-2">
              <Button
                size="sm"
                variant="outline"
                onClick={handleCopyCode}
                className="gap-1.5 text-xs font-semibold"
              >
                {copiedCode ? <Check className="h-4 w-4 text-emerald-400" /> : <Copy className="h-4 w-4" />}
                {copiedCode ? 'Nusxalandi!' : 'Nusxalash (Copy)'}
              </Button>
              <Button size="sm" onClick={() => setCiscoModalOpen(false)} className="text-xs">
                Yopish
              </Button>
            </div>
          </div>
        }
      >
        <div className="relative rounded-lg border border-border/80 bg-black/90 p-3 font-mono text-xs text-emerald-400 max-h-[380px] overflow-auto select-all">
          <pre className="whitespace-pre">{ciscoCode}</pre>
        </div>
      </Dialog>
    </div>
  )

  if (!win) {
    return (
      <div className="glass flex h-full min-h-0 flex-1 flex-col overflow-hidden rounded-xl shadow-lg">
        <div className="flex items-center gap-2.5 border-b border-border/50 px-4 py-2.5 bg-card/25 shrink-0">
          <Network className="h-5 w-5 text-emerald-400" />
          <div>
            <div className="text-xs font-semibold text-foreground">
              Subnet & VLSM Addressing Studio (IPAM)
            </div>
            <div className="text-[10.5px] text-muted-foreground">
              O‘zgaruvchan uzunlikdagi subnet maskalari (VLSM) va avtomatlashtirilgan IP manzillar boshqaruvi
            </div>
          </div>
        </div>
        {bodyContent}
      </div>
    )
  }

  return (
    <WindowFrame
      win={win}
      icon={<Network className="h-5 w-5 text-emerald-400" />}
      title="Subnet & VLSM Addressing Studio (IPAM)"
      sub="O‘zgaruvchan uzunlikdagi subnet maskalari va IPAM"
    >
      {bodyContent}
    </WindowFrame>
  )
}
