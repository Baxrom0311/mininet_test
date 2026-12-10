import { useEffect, useMemo, useState } from 'react'
import { Dialog } from '@/components/ui/dialog'
import { Button } from '@/components/ui/button'
import { Field, Input } from '@/components/ui/input'
import { Select } from '@/components/ui/select'
import { Switch } from '@/components/ui/checkbox'
import { Badge } from '@/components/ui/badge'
import { toast } from '@/components/ui/toast'
import { api, formatApiError } from '@/lib/api'
import { mutate, portsOf, updateLink, useStore } from '@/lib/store'
import {
  BER_OPTIONS,
  CABLE_FAULT_OPTIONS,
  CABLE_LENGTH_PRESETS,
  CABLE_TYPE_OPTIONS,
  DUPLEX_OPTIONS,
  getSimulatedPhyRegisters,
  getDefaultHardwareConfig,
  getDefaultMac,
  mapCableFaultToTdrStatus,
  MTU_PRESETS,
  type PortHardwareConfig,
  QDISC_OPTIONS,
  SPEED_OPTIONS,
  TRANSCEIVER_OPTIONS,
  validateMacAddress,
  validateMtu,
  buildHardwareConfigPayload,
  LOOPBACK_OPTIONS,
  MDIX_OPTIONS,
  type CableFault,
  type SpeedOption,
  type DuplexOption,
  type TransceiverOption,
  type CableType,
  type LoopbackMode,
  type MdixMode,
  type BerSimulation,
} from '@/lib/hardwareConfig'
import { cn } from '@/lib/utils'
import {
  AlertTriangle,
  Cable,
  CheckCircle2,
  Cpu,
  Gauge,
  Loader2,
  Network,
  RotateCcw,
  Save,
  Sliders,
  Zap,
} from 'lucide-react'

export interface HardwareConfigDialogProps {
  open: boolean
  onOpenChange: (open: boolean) => void
  deviceName: string
  initialPort?: number
  initialTab?: 'port_nic' | 'qdisc' | 'cable_tdr' | 'phy_regs'
  onSaved?: () => void
}

export function HardwareConfigDialog({
  open,
  onOpenChange,
  deviceName,
  initialPort,
  initialTab = 'port_nic',
  onSaved,
}: HardwareConfigDialogProps) {
  const p = useStore((s) => s.project)
  const dev = p.devices[deviceName]
  const devPorts = useMemo(() => (dev ? portsOf(p, deviceName) : {}), [p, deviceName, dev])
  const portNums = useMemo(() => Object.keys(devPorts).map(Number).sort((a, b) => a - b), [devPorts])

  // Determine active port
  const [selectedPort, setSelectedPort] = useState<number>(() => {
    if (initialPort && (devPorts[initialPort] || portNums.includes(initialPort))) return initialPort
    return portNums[0] || 1
  })

  // Synchronize when initialPort or device changes
  useEffect(() => {
    if (initialPort) {
      setSelectedPort(initialPort)
    } else if (portNums.length && !portNums.includes(selectedPort)) {
      setSelectedPort(portNums[0])
    }
  }, [initialPort, deviceName, portNums])

  // Active Tab state
  const [activeTab, setActiveTab] = useState<'port_nic' | 'qdisc' | 'cable_tdr' | 'phy_regs'>(initialTab)
  useEffect(() => {
    if (initialTab) setActiveTab(initialTab)
  }, [initialTab, open])

  // Current link & existing saved hardware config
  const linkInfo = devPorts[selectedPort]
  const link = linkInfo ? p.links[linkInfo.lid] : undefined
  const savedHardware = dev?.config?.hardware?.[String(selectedPort)] as Partial<PortHardwareConfig> | undefined

  // Hardware form state
  const [config, setConfig] = useState<PortHardwareConfig>(() =>
    getDefaultHardwareConfig(
      dev?.id ?? 1,
      selectedPort,
      dev?.type ?? 'host',
      link?.params,
      savedHardware
    )
  )

  // Reset form when port or device changes
  useEffect(() => {
    if (!dev) return
    const currentSaved = dev.config?.hardware?.[String(selectedPort)] as Partial<PortHardwareConfig> | undefined
    const curLink = devPorts[selectedPort] ? p.links[devPorts[selectedPort].lid] : undefined
    setConfig(
      getDefaultHardwareConfig(
        dev.id,
        selectedPort,
        dev.type,
        curLink?.params,
        currentSaved
      )
    )
  }, [selectedPort, deviceName, open])

  const [saving, setSaving] = useState(false)
  const [customMtu, setCustomMtu] = useState<boolean>(() => {
    return ![1500, 9000, 1400].includes(config.mtu)
  })

  // TDR diagnostic computations
  const tdrResult = useMemo(
    () => mapCableFaultToTdrStatus(config.cable_fault, config.cable_length_m, config.cable_type),
    [config.cable_fault, config.cable_length_m, config.cable_type]
  )

  // PHY Register computations
  const phyRegs = useMemo(() => getSimulatedPhyRegisters(config), [config])

  // MAC and MTU validations
  const isMacValid = validateMacAddress(config.mac)
  const isMtuValid = validateMtu(config.mtu)

  if (!dev) return null

  // Handle MAC reset to factory default
  const handleResetMac = () => {
    const defaultMac = getDefaultMac(dev.id, selectedPort, dev.type)
    setConfig((prev) => ({ ...prev, mac: defaultMac }))
    toast(`MAC manzil standart holatga qaytarildi: ${defaultMac}`, 'ok')
  }

  // Handle Speed change and suggest matching bandwidth
  const handleSpeedChange = (speedVal: string) => {
    const sOpt = SPEED_OPTIONS.find((s) => s.value === speedVal)
    setConfig((prev) => ({
      ...prev,
      speed: speedVal as SpeedOption,
      bw: sOpt ? sOpt.defaultBw : prev.bw,
    }))
  }

  // Save handler
  const handleSave = async () => {
    if (!isMacValid) {
      toast('Yaroqsiz MAC manzil! Iltimos, AA:BB:CC:DD:EE:FF formatida kiriting', 'error')
      setActiveTab('port_nic')
      return
    }
    if (!isMtuValid) {
      toast("Yaroqsiz MTU qiymati! MTU 68 dan 9216 baytgacha bo'lishi kerak", 'error')
      setActiveTab('port_nic')
      return
    }

    setSaving(true)
    const payload = buildHardwareConfigPayload(config)

    try {
      // 1. Call Backend Hardware API
      try {
        await api.post(`/api/device/${encodeURIComponent(deviceName)}/port/${selectedPort}/hardware`, payload)
      } catch {
        // Fallback or demo driver / offline support
      }

      // 2. Update Zustand store: store in dev.config.hardware
      mutate((proj) => {
        const d = proj.devices[deviceName]
        if (!d) return
        d.config = d.config || {}
        d.config.hardware = d.config.hardware || {}
        d.config.hardware[String(selectedPort)] = payload
      })

      // 3. Update link parameters if this port has an active link
      if (linkInfo?.lid) {
        await updateLink(linkInfo.lid, {
          bw: payload.bw,
          delay: payload.delay,
          jitter: payload.jitter,
          loss: payload.loss,
          queue: payload.queue,
          qdisc: payload.qdisc,
        })
      }

      toast(
        `${deviceName} port eth${selectedPort}: apparat (hardware) va kabel sozlamalari saqlandi`,
        'ok'
      )
      onSaved?.()
      onOpenChange(false)
    } catch (err: unknown) {
      toast(formatApiError(err, 'Saqlashda xatolik yuz berdi'), 'error')
    } finally {
      setSaving(false)
    }
  }

  return (
    <Dialog
      open={open}
      onOpenChange={onOpenChange}
      className="w-[min(760px,96vw)] max-h-[90vh] p-0 overflow-hidden bg-zinc-950 border-zinc-800"
      title={
        <div className="flex flex-wrap items-center justify-between gap-3 border-b border-zinc-800 bg-zinc-900/90 px-5 py-3.5">
          <div className="flex items-center gap-2.5">
            <div className="flex h-8 w-8 items-center justify-center rounded-lg border border-sky-500/30 bg-sky-500/10 text-sky-400">
              <Cpu className="h-4 w-4" />
            </div>
            <div>
              <div className="flex items-center gap-2">
                <span className="text-sm font-bold text-zinc-100">Apparat & Port Konfiguratsiyasi</span>
                <Badge variant="outline" className="border-sky-500/40 bg-sky-500/15 font-mono text-[10px] text-sky-300">
                  {deviceName}
                </Badge>
                <Badge variant="outline" className="border-zinc-700 bg-zinc-800 font-mono text-[10px] text-zinc-300">
                  eth{selectedPort}
                </Badge>
              </div>
              <p className="text-[11px] text-zinc-400">
                PHY qatlami, MAC drayveri, Linux tc qdisc navbatlari va TDR kabel diagnostikasi
              </p>
            </div>
          </div>

          {/* Port Switcher if device has multiple ports */}
          {portNums.length > 1 && (
            <div className="flex items-center gap-1.5 rounded-lg border border-zinc-700/80 bg-zinc-950 p-1">
              <span className="px-1.5 text-[10.5px] font-mono text-zinc-400">Port:</span>
              {portNums.map((pt) => (
                <button
                  key={pt}
                  onClick={() => setSelectedPort(pt)}
                  className={cn(
                    'rounded px-2 py-0.5 font-mono text-xs font-semibold transition-all',
                    selectedPort === pt
                      ? 'bg-sky-600 text-white shadow-sm'
                      : 'text-zinc-400 hover:bg-zinc-800 hover:text-zinc-200'
                  )}
                >
                  eth{pt}
                </button>
              ))}
            </div>
          )}
        </div>
      }
      footer={
        <div className="flex w-full items-center justify-between border-t border-zinc-800/90 bg-zinc-900/60 px-5 py-3">
          <div className="flex items-center gap-2 text-xs font-mono text-zinc-400">
            <span
              className={cn(
                'h-2 w-2 rounded-full',
                tdrResult.healthy ? 'bg-emerald-400 shadow-[0_0_6px_#34d399]' : 'bg-rose-500 shadow-[0_0_6px_#ef4444]'
              )}
            />
            <span>Holat: <strong className={tdrResult.healthy ? 'text-emerald-300' : 'text-rose-400'}>{tdrResult.status}</strong></span>
            <span className="text-zinc-600">|</span>
            <span>Kabel: <strong className="text-zinc-300">{config.cable_length_m}m {config.cable_type}</strong></span>
          </div>

          <div className="flex items-center gap-2">
            <Button size="sm" variant="outline" onClick={() => onOpenChange(false)}>
              Bekor qilish
            </Button>
            <Button
              size="sm"
              disabled={saving || !isMacValid || !isMtuValid}
              onClick={handleSave}
              className="bg-sky-600 font-medium text-white hover:bg-sky-500 shadow-sm gap-1.5"
            >
              {saving ? <Loader2 className="h-3.5 w-3.5 animate-spin" /> : <Save className="h-3.5 w-3.5" />}
              Saqlash
            </Button>
          </div>
        </div>
      }
    >
      <div className="flex flex-col">
        {/* Modern Tab Bar */}
        <div className="grid grid-cols-4 border-b border-zinc-800 bg-zinc-900/50 p-1 gap-1 text-xs font-mono">
          <button
            onClick={() => setActiveTab('port_nic')}
            className={cn(
              'flex items-center justify-center gap-1.5 rounded-md px-3 py-2 transition-all',
              activeTab === 'port_nic'
                ? 'bg-zinc-800 font-bold text-sky-400 shadow'
                : 'text-zinc-400 hover:bg-zinc-850 hover:text-zinc-200'
            )}
          >
            <span>🔌</span>
            <span>Port & NIC</span>
          </button>

          <button
            onClick={() => setActiveTab('qdisc')}
            className={cn(
              'flex items-center justify-center gap-1.5 rounded-md px-3 py-2 transition-all',
              activeTab === 'qdisc'
                ? 'bg-zinc-800 font-bold text-amber-400 shadow'
                : 'text-zinc-400 hover:bg-zinc-850 hover:text-zinc-200'
            )}
          >
            <span>📊</span>
            <span>Navbatlar & Qdisc</span>
          </button>

          <button
            onClick={() => setActiveTab('cable_tdr')}
            className={cn(
              'flex items-center justify-center gap-1.5 rounded-md px-3 py-2 transition-all',
              activeTab === 'cable_tdr'
                ? 'bg-zinc-800 font-bold text-emerald-400 shadow'
                : 'text-zinc-400 hover:bg-zinc-850 hover:text-zinc-200'
            )}
          >
            <span>🧵</span>
            <span>Kabel & TDR</span>
          </button>

          <button
            onClick={() => setActiveTab('phy_regs')}
            className={cn(
              'flex items-center justify-center gap-1.5 rounded-md px-3 py-2 transition-all',
              activeTab === 'phy_regs'
                ? 'bg-zinc-800 font-bold text-violet-400 shadow'
                : 'text-zinc-400 hover:bg-zinc-850 hover:text-zinc-200'
            )}
          >
            <span>⚡</span>
            <span>PHY & Registrlar</span>
          </button>
        </div>

        {/* Tab Body Content */}
        <div className="max-h-[58vh] overflow-y-auto p-5">
          {/* ────────────────── Tab 1: 🔌 Port & NIC ────────────────── */}
          {activeTab === 'port_nic' && (
            <div className="space-y-4">
              <div className="rounded-lg border border-sky-500/20 bg-sky-500/5 p-3 text-xs text-sky-200 flex items-start gap-2.5">
                <Network className="h-4 w-4 text-sky-400 shrink-0 mt-0.5" />
                <div>
                  <span className="font-semibold text-sky-300">NIC va Ethernet Interfeys Parametrlari:</span>
                  <div className="text-[11.5px] text-zinc-400 mt-0.5">
                    Port tezligi (Speed), yarim/toliq dupleks, MTU hajmi, transiver turi va apparat MAC manzilini belgilang.
                  </div>
                </div>
              </div>

              <div className="grid grid-cols-1 md:grid-cols-2 gap-4">
                {/* Speed (Tezlik) */}
                <Field label="Port Tezligi (Link Speed)">
                  <Select
                    value={config.speed}
                    onChange={handleSpeedChange}
                    options={SPEED_OPTIONS.map((s) => ({ value: s.value, label: s.label }))}
                  />
                </Field>

                {/* Duplex */}
                <Field label="Dupleks Rejimi (Duplex Mode)">
                  <Select
                    value={config.duplex}
                    onChange={(v) => setConfig((prev) => ({ ...prev, duplex: v as DuplexOption }))}
                    options={DUPLEX_OPTIONS.map((d) => ({ value: d.value, label: d.label }))}
                  />
                </Field>

                {/* Transceiver Type */}
                <Field label="Transiver Turi (Transceiver / SFP+ / Media)">
                  <Select
                    value={config.transceiver}
                    onChange={(v) => setConfig((prev) => ({ ...prev, transceiver: v as TransceiverOption }))}
                    options={TRANSCEIVER_OPTIONS.map((t) => ({
                      value: t.value,
                      label: `${t.label} (${t.media})`,
                    }))}
                  />
                </Field>

                {/* Auto-Negotiation Toggle */}
                <div className="flex flex-col justify-center rounded-lg border border-zinc-800 bg-zinc-900/60 p-3">
                  <div className="flex items-center justify-between">
                    <div>
                      <div className="text-xs font-semibold text-zinc-200">Auto-Negotiation</div>
                      <div className="text-[11px] text-zinc-400">
                        Qarama-qarshi tomon bilan tezlik va dupleksni avtomatik kelishish
                      </div>
                    </div>
                    <Switch
                      checked={config.autoneg}
                      onChange={(checked) => setConfig((prev) => ({ ...prev, autoneg: checked }))}
                    />
                  </div>
                </div>
              </div>

              {/* MTU & MAC Address Row */}
              <div className="grid grid-cols-1 md:grid-cols-2 gap-4 pt-1">
                {/* MTU */}
                <Field
                  label={
                    <div className="flex items-center justify-between">
                      <span>MTU (Maximum Transmission Unit)</span>
                      {!isMtuValid && <span className="text-[10px] text-rose-400">68 - 9216 oralig'ida bo'lishi kerak</span>}
                    </div>
                  }
                >
                  <div className="space-y-2">
                    <div className="grid grid-cols-3 gap-1.5">
                      {MTU_PRESETS.map((m) => (
                        <button
                          key={m.value}
                          type="button"
                          onClick={() => {
                            setCustomMtu(false)
                            setConfig((prev) => ({ ...prev, mtu: m.value }))
                          }}
                          className={cn(
                            'rounded border py-1 font-mono text-[11px] font-semibold transition-all',
                            config.mtu === m.value && !customMtu
                              ? 'border-sky-500 bg-sky-500/20 text-sky-300'
                              : 'border-zinc-700 bg-zinc-900 text-zinc-400 hover:bg-zinc-800 hover:text-white'
                          )}
                        >
                          {m.value}
                        </button>
                      ))}
                    </div>

                    <div className="flex items-center gap-2">
                      <Input
                        type="number"
                        min="68"
                        max="9216"
                        value={config.mtu}
                        onChange={(e) => {
                          const val = parseInt(e.target.value, 10)
                          setCustomMtu(true)
                          setConfig((prev) => ({ ...prev, mtu: isNaN(val) ? 0 : val }))
                        }}
                        className={cn(
                          'font-mono text-xs',
                          !isMtuValid ? 'border-rose-500 focus-visible:ring-rose-500' : ''
                        )}
                        placeholder="Masalan: 1500"
                      />
                      <span className="text-[11px] font-mono text-zinc-500 shrink-0">bayt</span>
                    </div>
                  </div>
                </Field>

                {/* MAC Address */}
                <Field
                  label={
                    <div className="flex items-center justify-between">
                      <span>Apparat MAC Manzili</span>
                      {!isMacValid ? (
                        <span className="text-[10px] text-rose-400">Noto'g'ri MAC formati</span>
                      ) : (
                        <span className="text-[10px] text-emerald-400">Yaroqli MAC ✓</span>
                      )}
                    </div>
                  }
                >
                  <div className="space-y-2">
                    <div className="flex items-center gap-1.5">
                      <Input
                        value={config.mac}
                        onChange={(e) => setConfig((prev) => ({ ...prev, mac: e.target.value }))}
                        className={cn(
                          'font-mono text-xs',
                          !isMacValid
                            ? 'border-rose-500 text-rose-300 focus-visible:ring-rose-500'
                            : 'border-emerald-500/60 text-emerald-300'
                        )}
                        placeholder="00:00:00:00:01:01"
                      />
                      <Button
                        size="sm"
                        variant="outline"
                        type="button"
                        onClick={handleResetMac}
                        title="Standart apparat MAC manziliga qaytarish"
                        className="h-8 px-2.5 text-xs text-zinc-300 gap-1 shrink-0 hover:text-white"
                      >
                        <RotateCcw className="h-3 w-3" />
                        Reset
                      </Button>
                    </div>
                    <div className="text-[10.5px] text-zinc-400">
                      Standart format: <span className="font-mono text-zinc-300">00:00:00:XX:XX:XX</span> (Qurilma ID va port raqamidan olinadi).
                    </div>
                  </div>
                </Field>
              </div>
            </div>
          )}

          {/* ────────────────── Tab 2: 📊 Navbatlar & Qdisc ────────────────── */}
          {activeTab === 'qdisc' && (
            <div className="space-y-4">
              <div className="rounded-lg border border-amber-500/20 bg-amber-500/5 p-3 text-xs text-amber-200 flex items-start gap-2.5">
                <Sliders className="h-4 w-4 text-amber-400 shrink-0 mt-0.5" />
                <div>
                  <span className="font-semibold text-amber-300">Linux Traffic Control (tc qdisc) & Navbatlar:</span>
                  <div className="text-[11.5px] text-zinc-400 mt-0.5">
                    O'tkazish qobiliyati (Bandwidth), paket kechikishi (Delay), jitter tebranishi, paket yo'qotish va navbat algoritmini boshqaring.
                  </div>
                </div>
              </div>

              {/* Qdisc Algorithm Selector */}
              <Field label="Qdisc Navbat Algoritmi (Queuing Discipline)">
                <div className="grid grid-cols-1 md:grid-cols-3 gap-2">
                  {QDISC_OPTIONS.map((q) => (
                    <button
                      key={q.value}
                      type="button"
                      onClick={() => setConfig((prev) => ({ ...prev, qdisc: q.value }))}
                      className={cn(
                        'flex flex-col text-left rounded-lg border p-2.5 transition-all',
                        config.qdisc === q.value
                          ? 'border-amber-500 bg-amber-500/15 shadow-sm'
                          : 'border-zinc-800 bg-zinc-900/60 hover:bg-zinc-850 hover:border-zinc-700'
                      )}
                    >
                      <div className="flex items-center justify-between">
                        <span className="font-mono text-xs font-bold text-zinc-100">{q.label}</span>
                        {config.qdisc === q.value && <CheckCircle2 className="h-3.5 w-3.5 text-amber-400" />}
                      </div>
                      <span className="text-[10px] text-zinc-400 mt-1">{q.desc}</span>
                    </button>
                  ))}
                </div>
              </Field>

              {/* Bandwidth, Delay, Jitter, Loss, Queue Limits */}
              <div className="grid grid-cols-1 md:grid-cols-2 gap-4">
                {/* Bandwidth */}
                <Field label="O'tkazish Qobiliyati (Bandwidth, Mbit/s)">
                  <div className="space-y-1.5">
                    <Input
                      type="number"
                      min="1"
                      max="100000"
                      value={config.bw}
                      onChange={(e) => setConfig((prev) => ({ ...prev, bw: parseFloat(e.target.value) || 1 }))}
                      className="font-mono text-xs"
                    />
                    <div className="flex items-center gap-1 text-[10px] font-mono text-zinc-400">
                      <span>Tezkor:</span>
                      {[10, 50, 100, 1000, 10000].map((v) => (
                        <button
                          key={v}
                          type="button"
                          onClick={() => setConfig((prev) => ({ ...prev, bw: v }))}
                          className="rounded border border-zinc-700/80 bg-zinc-900 px-1.5 py-0.5 hover:bg-zinc-800 text-zinc-300"
                        >
                          {v >= 1000 ? `${v / 1000}G` : `${v}M`}
                        </button>
                      ))}
                    </div>
                  </div>
                </Field>

                {/* Delay */}
                <Field label="Paket Kechikishi (Delay, masalan 1ms, 10ms)">
                  <div className="space-y-1.5">
                    <Input
                      value={config.delay}
                      onChange={(e) => setConfig((prev) => ({ ...prev, delay: e.target.value.trim() }))}
                      className="font-mono text-xs"
                      placeholder="1ms"
                    />
                    <div className="flex items-center gap-1 text-[10px] font-mono text-zinc-400">
                      <span>Tezkor:</span>
                      {['0.1ms', '1ms', '5ms', '20ms', '50ms'].map((d) => (
                        <button
                          key={d}
                          type="button"
                          onClick={() => setConfig((prev) => ({ ...prev, delay: d }))}
                          className="rounded border border-zinc-700/80 bg-zinc-900 px-1.5 py-0.5 hover:bg-zinc-800 text-zinc-300"
                        >
                          {d}
                        </button>
                      ))}
                    </div>
                  </div>
                </Field>

                {/* Jitter */}
                <Field label="Jitter Tebranishi (masalan 0ms, 2ms)">
                  <Input
                    value={config.jitter}
                    onChange={(e) => setConfig((prev) => ({ ...prev, jitter: e.target.value.trim() }))}
                    className="font-mono text-xs"
                    placeholder="0ms"
                  />
                </Field>

                {/* Packet Loss */}
                <Field label="Paket Yo'qotish (Packet Loss, %)">
                  <div className="space-y-1.5">
                    <Input
                      type="number"
                      min="0"
                      max="100"
                      step="0.1"
                      value={config.loss}
                      onChange={(e) => setConfig((prev) => ({ ...prev, loss: parseFloat(e.target.value) || 0 }))}
                      className="font-mono text-xs"
                    />
                    <div className="flex items-center gap-1 text-[10px] font-mono text-zinc-400">
                      <span>Tezkor:</span>
                      {[0, 0.5, 1, 3, 10].map((l) => (
                        <button
                          key={l}
                          type="button"
                          onClick={() => setConfig((prev) => ({ ...prev, loss: l }))}
                          className="rounded border border-zinc-700/80 bg-zinc-900 px-1.5 py-0.5 hover:bg-zinc-800 text-zinc-300"
                        >
                          {l}%
                        </button>
                      ))}
                    </div>
                  </div>
                </Field>

                {/* Queue Limit */}
                <Field label="Navbat Hajmi / Chegarasi (Queue Limit, paketlar soni)">
                  <Input
                    type="number"
                    min="1"
                    max="10000"
                    value={config.queue}
                    onChange={(e) => setConfig((prev) => ({ ...prev, queue: parseInt(e.target.value, 10) || 100 }))}
                    className="font-mono text-xs"
                  />
                </Field>
              </div>
            </div>
          )}

          {/* ────────────────── Tab 3: 🧵 Kabel & TDR Diagnostikasi ────────────────── */}
          {activeTab === 'cable_tdr' && (
            <div className="space-y-4">
              <div className="rounded-lg border border-emerald-500/20 bg-emerald-500/5 p-3 text-xs text-emerald-200 flex items-start gap-2.5">
                <Cable className="h-4 w-4 text-emerald-400 shrink-0 mt-0.5" />
                <div>
                  <span className="font-semibold text-emerald-300">Kabel Texnik Xususiyatlari & TDR Diagnostikasi:</span>
                  <div className="text-[11.5px] text-zinc-400 mt-0.5">
                    Kabel toifasi (Cat5e / Cat6 / Cat7 / Optika), uzunlik va nuqsonlar simulyatsiyasi (uzilish, qisqa tutashuv, so'nish).
                  </div>
                </div>
              </div>

              {/* Cable Specs Row */}
              <div className="grid grid-cols-1 md:grid-cols-2 gap-4">
                {/* Cable Type */}
                <Field label="Kabel Turi (Cable Type)">
                  <Select
                    value={config.cable_type}
                    onChange={(v) => setConfig((prev) => ({ ...prev, cable_type: v as CableType }))}
                    options={CABLE_TYPE_OPTIONS.map((c) => ({
                      value: c.value,
                      label: `${c.label} (${c.maxFreq})`,
                    }))}
                  />
                </Field>

                {/* Cable Length */}
                <Field label="Kabel Uzunligi (Meters)">
                  <div className="space-y-1.5">
                    <Input
                      type="number"
                      min="1"
                      max="10000"
                      value={config.cable_length_m}
                      onChange={(e) =>
                        setConfig((prev) => ({ ...prev, cable_length_m: parseFloat(e.target.value) || 1 }))
                      }
                      className="font-mono text-xs"
                    />
                    <div className="flex items-center gap-1 text-[10px] font-mono text-zinc-400">
                      <span>Standart uzunliklar:</span>
                      {CABLE_LENGTH_PRESETS.map((len) => (
                        <button
                          key={len}
                          type="button"
                          onClick={() => setConfig((prev) => ({ ...prev, cable_length_m: len }))}
                          className="rounded border border-zinc-700/80 bg-zinc-900 px-1.5 py-0.5 hover:bg-zinc-800 text-zinc-300"
                        >
                          {len}m
                        </button>
                      ))}
                    </div>
                  </div>
                </Field>
              </div>

              {/* Cable Fault Simulation Selector */}
              <Field label="Kabel Nuqsonlari Simulyatsiyasi (Fault Injection)">
                <div className="space-y-2">
                  <Select
                    value={config.cable_fault}
                    onChange={(v) => setConfig((prev) => ({ ...prev, cable_fault: v as CableFault }))}
                    options={CABLE_FAULT_OPTIONS.map((f) => ({
                      value: f.value,
                      label: f.label,
                    }))}
                  />
                  <div className="text-[11px] text-zinc-400">
                    Tanlangan nuqson TDR reflektometriyasida simlar uzilishi, aks-sado to'lqini va link uzilishini yuzaga keltiradi.
                  </div>
                </div>
              </Field>

              {/* TDR Pinout & Reflectometry Visualizer */}
              <div className="overflow-hidden rounded-xl border border-zinc-800 bg-gradient-to-b from-zinc-900 via-zinc-950 to-black p-4 shadow-xl">
                <div className="flex items-center justify-between border-b border-zinc-800 pb-3">
                  <div className="flex items-center gap-2">
                    <Gauge className="h-4 w-4 text-emerald-400" />
                    <span className="font-mono text-xs font-bold text-zinc-200">
                      TDR (Time Domain Reflectometry) Jonli Diagnostika
                    </span>
                  </div>
                  <Badge
                    variant="outline"
                    className={cn(
                      'font-mono text-[10px] font-semibold',
                      tdrResult.status === 'NORMAL'
                        ? 'border-emerald-500/40 bg-emerald-500/10 text-emerald-300'
                        : 'border-rose-500/40 bg-rose-500/10 text-rose-300'
                    )}
                  >
                    {tdrResult.statusText}
                  </Badge>
                </div>

                {/* 8-Pin Color Diagram */}
                <div className="mt-3.5 space-y-2">
                  <div className="text-[11px] font-mono text-zinc-400">
                    EIA/TIA-568B RJ45 8-Pin Holati (Juftliklar 1-2, 3-6, 4-5, 7-8):
                  </div>

                  <div className="grid grid-cols-4 md:grid-cols-8 gap-2">
                    {tdrResult.pins.map((pin) => (
                      <div
                        key={pin.pin}
                        className={cn(
                          'flex flex-col items-center justify-between rounded-lg border p-2 text-center transition-all',
                          pin.state === 'OK'
                            ? 'border-emerald-500/30 bg-emerald-500/5'
                            : pin.state === 'OPEN'
                            ? 'border-rose-500/60 bg-rose-500/15 animate-pulse'
                            : pin.state === 'SHORT'
                            ? 'border-amber-500/60 bg-amber-500/15'
                            : 'border-purple-500/40 bg-purple-500/10'
                        )}
                      >
                        <span className="font-mono text-[10px] font-bold text-zinc-300">PIN {pin.pin}</span>
                        <div
                          className="my-1.5 h-6 w-3 rounded-sm shadow-sm"
                          style={{ backgroundColor: pin.color }}
                          title={`Pin ${pin.pin} (${pin.role})`}
                        />
                        <span className="font-mono text-[9px] text-zinc-400 truncate w-full">{pin.pair}</span>
                        <span
                          className={cn(
                            'mt-1 rounded px-1 text-[8.5px] font-bold uppercase',
                            pin.state === 'OK'
                              ? 'bg-emerald-500/20 text-emerald-300'
                              : 'bg-rose-500/20 text-rose-300'
                          )}
                        >
                          {pin.state}
                        </span>
                      </div>
                    ))}
                  </div>
                </div>

                {/* TDR Metrics Grid */}
                <div className="mt-4 grid grid-cols-2 md:grid-cols-4 gap-2.5 rounded-lg border border-zinc-800/80 bg-zinc-900/60 p-2.5 font-mono text-xs">
                  <div>
                    <span className="text-[10px] text-zinc-500">To'lqin Qarshiligi:</span>
                    <div className="font-bold text-zinc-200">
                      {tdrResult.impedance_ohm === 9999 ? '∞ Ω (Ochiq)' : `${tdrResult.impedance_ohm} Ω`}
                    </div>
                  </div>
                  <div>
                    <span className="text-[10px] text-zinc-500">Aks-sado (Reflection):</span>
                    <div className="font-bold text-zinc-200">{tdrResult.reflection_pct}%</div>
                  </div>
                  <div>
                    <span className="text-[10px] text-zinc-500">Signal So'nishi (Loss):</span>
                    <div className="font-bold text-zinc-200">{tdrResult.attenuation_db.toFixed(1)} dB</div>
                  </div>
                  <div>
                    <span className="text-[10px] text-zinc-500">Nuqson Masofasi:</span>
                    <div className="font-bold text-amber-300">
                      {tdrResult.fault_distance_m !== null ? `${tdrResult.fault_distance_m}m` : 'Nuqson yo\'q'}
                    </div>
                  </div>
                </div>
              </div>
            </div>
          )}

          {/* ────────────────── Tab 4: ⚡ PHY Registrlari & Loopback ────────────────── */}
          {activeTab === 'phy_regs' && (
            <div className="space-y-4">
              <div className="rounded-lg border border-violet-500/20 bg-violet-500/5 p-3 text-xs text-violet-200 flex items-start gap-2.5">
                <Zap className="h-4 w-4 text-violet-400 shrink-0 mt-0.5" />
                <div>
                  <span className="font-semibold text-violet-300">IEEE 802.3 PHY Registrlari, EEE & Loopback:</span>
                  <div className="text-[11.5px] text-zinc-400 mt-0.5">
                    Transiver ichki apparat registrlari (BMCR 0x00, BMSR 0x01), energiyani tejovchi Ethernet (802.3az), MDI-X va xatoliklar (BER).
                  </div>
                </div>
              </div>

              <div className="grid grid-cols-1 md:grid-cols-2 gap-4">
                {/* Loopback Mode */}
                <Field label="Loopback Halqa Rejimi (Test Loopback)">
                  <Select
                    value={config.loopback}
                    onChange={(v) => setConfig((prev) => ({ ...prev, loopback: v as LoopbackMode }))}
                    options={LOOPBACK_OPTIONS.map((l) => ({
                      value: l.value,
                      label: l.label,
                    }))}
                  />
                </Field>

                {/* MDI/MDI-X */}
                <Field label="MDI / MDI-X (Krossover konfiguratsiyasi)">
                  <Select
                    value={config.mdix}
                    onChange={(v) => setConfig((prev) => ({ ...prev, mdix: v as MdixMode }))}
                    options={MDIX_OPTIONS.map((m) => ({
                      value: m.value,
                      label: m.label,
                    }))}
                  />
                </Field>

                {/* BER Simulation */}
                <Field label="Bit Error Rate (BER) Simulyatsiyasi">
                  <Select
                    value={config.ber}
                    onChange={(v) => setConfig((prev) => ({ ...prev, ber: v as BerSimulation }))}
                    options={BER_OPTIONS.map((b) => ({
                      value: b.value,
                      label: b.label,
                    }))}
                  />
                </Field>

                {/* Energy Efficient Ethernet Toggle */}
                <div className="flex flex-col justify-center rounded-lg border border-zinc-800 bg-zinc-900/60 p-3">
                  <div className="flex items-center justify-between">
                    <div>
                      <div className="text-xs font-semibold text-zinc-200">Energy Efficient Ethernet (EEE)</div>
                      <div className="text-[11px] text-zinc-400">
                        IEEE 802.3az Low Power Idle (LPI) — tarmoq trafigi yo'qligida energiya tejash
                      </div>
                    </div>
                    <Switch
                      checked={config.eee}
                      onChange={(checked) => setConfig((prev) => ({ ...prev, eee: checked }))}
                    />
                  </div>
                </div>
              </div>

              {/* Loopback Warning if active */}
              {config.loopback !== 'none' && (
                <div className="flex items-center gap-2 rounded-lg border border-amber-500/40 bg-amber-500/10 p-2.5 text-xs text-amber-300">
                  <AlertTriangle className="h-4 w-4 shrink-0 text-amber-400" />
                  <span>
                    Diqqat: <strong>{config.loopback}</strong> halqasi yoqilgan. Barcha jo'natilgan freymlar tashqi tarmoqqa chiqmasdan to'g'ridan-to'g'ri qurilmaning o'ziga qaytariladi!
                  </span>
                </div>
              )}

              {/* PHY Registers Live Inspection Panel */}
              <div className="rounded-xl border border-zinc-800 bg-zinc-950 p-3.5 space-y-3 font-mono">
                <div className="flex items-center justify-between border-b border-zinc-800 pb-2 text-xs">
                  <span className="font-bold text-zinc-200">PHY Apparat Registrlari (IEEE 802.3 MII/MDIO):</span>
                  <span className="text-[10px] text-zinc-500">Live MDIO Register Dumps</span>
                </div>

                <div className="grid grid-cols-2 md:grid-cols-4 gap-2.5 text-xs">
                  <div className="rounded-lg border border-zinc-800 bg-zinc-900/80 p-2.5">
                    <div className="text-[10px] text-zinc-400">0x00 BMCR Control:</div>
                    <div className="text-sm font-bold text-sky-400 mt-0.5">{phyRegs.bmcrHex}</div>
                    <div className="text-[9.5px] text-zinc-500 mt-1">
                      {config.loopback === 'internal' ? 'Bit 14: Loopback ON' : 'Bit 14: Loopback OFF'}
                    </div>
                  </div>

                  <div className="rounded-lg border border-zinc-800 bg-zinc-900/80 p-2.5">
                    <div className="text-[10px] text-zinc-400">0x01 BMSR Status:</div>
                    <div className="text-sm font-bold text-emerald-400 mt-0.5">{phyRegs.bmsrHex}</div>
                    <div className="text-[9.5px] text-zinc-500 mt-1">
                      {phyRegs.linkActive ? 'Bit 2: Link UP ✓' : 'Bit 2: Link DOWN ✗'}
                    </div>
                  </div>

                  <div className="rounded-lg border border-zinc-800 bg-zinc-900/80 p-2.5">
                    <div className="text-[10px] text-zinc-400">0x04 ANAR Reklama:</div>
                    <div className="text-sm font-bold text-amber-400 mt-0.5">{phyRegs.anarHex}</div>
                    <div className="text-[9.5px] text-zinc-500 mt-1">
                      {config.autoneg ? '1000/100/10 Adv' : 'Disabled'}
                    </div>
                  </div>

                  <div className="rounded-lg border border-zinc-800 bg-zinc-900/80 p-2.5">
                    <div className="text-[10px] text-zinc-400">0x3C EEE Holati:</div>
                    <div className="text-sm font-bold text-violet-400 mt-0.5">{phyRegs.eeeHex}</div>
                    <div className="text-[9.5px] text-zinc-500 mt-1">
                      {config.eee ? '802.3az Faol' : 'O\'chirilgan'}
                    </div>
                  </div>
                </div>
              </div>
            </div>
          )}
        </div>
      </div>
    </Dialog>
  )
}
