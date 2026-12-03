/**
 * Hardware & Port Configuration Types, Presets, and TDR Diagnostics Engine
 */

export type SpeedOption = '10 Mbps' | '100 Mbps' | '1 Gbps' | '10 Gbps' | '25 Gbps' | '40 Gbps' | '100 Gbps'
export type DuplexOption = 'full' | 'half'
export type TransceiverOption = '1000BASE-T RJ45' | '10GBASE-SR SFP+' | '100BASE-TX' | '10GBASE-T' | '40GBASE-SR4'
export type QdiscAlgorithm = 'fifo' | 'fq_codel' | 'prio'
export type CableType = 'Cat5e UTP' | 'Cat6 UTP' | 'Cat6A STP' | 'Cat7' | 'Fiber OM3' | 'Fiber OS2'
export type CableFault = 'none' | 'open_pair_1_2' | 'short_pair_3_6' | 'attenuation' | 'cross_talk'
export type LoopbackMode = 'none' | 'internal' | 'remote'
export type MdixMode = 'auto' | 'mdi' | 'mdix'
export type BerSimulation = '< 1.0e-12' | '1.0e-9' | '1.0e-5'

export interface PortHardwareConfig {
  speed: SpeedOption
  duplex: DuplexOption
  mtu: number
  mac: string
  transceiver: TransceiverOption
  autoneg: boolean
  bw: number
  delay: string
  jitter: string
  loss: number
  queue: number
  qdisc: QdiscAlgorithm
  cable_type: CableType
  cable_length_m: number
  cable_fault: CableFault
  loopback: LoopbackMode
  eee: boolean
  mdix: MdixMode
  ber: BerSimulation
}

export const SPEED_OPTIONS: { value: SpeedOption; label: string; defaultBw: number }[] = [
  { value: '10 Mbps', label: '10 Mbps (Legacy Ethernet 10BASE-T)', defaultBw: 10 },
  { value: '100 Mbps', label: '100 Mbps (Fast Ethernet 100BASE-TX)', defaultBw: 100 },
  { value: '1 Gbps', label: '1 Gbps (Gigabit Ethernet 1000BASE-T)', defaultBw: 1000 },
  { value: '10 Gbps', label: '10 Gbps (10 Gigabit Ethernet 10GBASE-SR/T)', defaultBw: 10000 },
  { value: '25 Gbps', label: '25 Gbps (25GbE Data Center)', defaultBw: 25000 },
  { value: '40 Gbps', label: '40 Gbps (40GbE QSFP+ High Speed)', defaultBw: 40000 },
  { value: '100 Gbps', label: '100 Gbps (100GbE Backbone)', defaultBw: 100000 },
]

export const DUPLEX_OPTIONS: { value: DuplexOption; label: string; desc: string }[] = [
  { value: 'full', label: 'Full Duplex', desc: 'Bir vaqtning ozida ikki tomonlama toliq uzatish (kolliziyasiz)' },
  { value: 'half', label: 'Half Duplex', desc: 'Yarim dupleks — CSMA/CD toqnashuv xavfi bilan' },
]

export const MTU_PRESETS: { value: number; label: string; desc: string }[] = [
  { value: 1500, label: '1500 Standart MTU', desc: 'Standart Ethernet freym hajmi' },
  { value: 9000, label: '9000 Jumbo Frame', desc: 'Yuqori unumdorlikdagi SAN va Data Center oqimi' },
  { value: 1400, label: '1400 VPN / GRE', desc: 'PPPoE, IPsec va VXLAN tunnel qoshimcha sarlavhalari uchun' },
]

export const TRANSCEIVER_OPTIONS: { value: TransceiverOption; label: string; media: string; distance: string }[] = [
  { value: '1000BASE-T RJ45', label: '1000BASE-T RJ45', media: 'Mis kabel (Copper UTP/STP)', distance: '100m' },
  { value: '10GBASE-SR SFP+', label: '10GBASE-SR SFP+', media: 'Optik tola (850nm Multi-mode)', distance: '300m' },
  { value: '100BASE-TX', label: '100BASE-TX', media: 'Fast Ethernet mis RJ45', distance: '100m' },
  { value: '10GBASE-T', label: '10GBASE-T', media: '10G Mis kabel (Cat6A/Cat7)', distance: '100m' },
  { value: '40GBASE-SR4', label: '40GBASE-SR4', media: 'QSFP+ MPO/MTP Multi-mode', distance: '150m' },
]

export const QDISC_OPTIONS: { value: QdiscAlgorithm; label: string; desc: string }[] = [
  { value: 'fifo', label: 'FIFO / DropTail', desc: 'Klassik birinchi kelgan birinchi chiqadi navbati' },
  { value: 'fq_codel', label: 'FQ_CoDel', desc: 'Fair Queueing + CoDel (Bufferbloat va kechikishni kamaytiradi)' },
  { value: 'prio', label: 'Prio (Priority)', desc: 'Band 0-2 ustuvorlik navbatlari (TOS / DiffServ asosida)' },
]

export const CABLE_TYPE_OPTIONS: { value: CableType; label: string; maxFreq: string; maxLen: string; media: 'copper' | 'fiber' }[] = [
  { value: 'Cat5e UTP', label: 'Cat5e UTP', maxFreq: '100 MHz', maxLen: '100m', media: 'copper' },
  { value: 'Cat6 UTP', label: 'Cat6 UTP', maxFreq: '250 MHz', maxLen: '100m', media: 'copper' },
  { value: 'Cat6A STP', label: 'Cat6A STP', maxFreq: '500 MHz', maxLen: '100m', media: 'copper' },
  { value: 'Cat7', label: 'Cat7 S/FTP', maxFreq: '600 MHz', maxLen: '100m', media: 'copper' },
  { value: 'Fiber OM3', label: 'Fiber OM3', maxFreq: '2000 MHz·km', maxLen: '300m', media: 'fiber' },
  { value: 'Fiber OS2', label: 'Fiber OS2', maxFreq: 'Single-mode', maxLen: '10000m', media: 'fiber' },
]

export const CABLE_LENGTH_PRESETS = [2, 15, 50, 100]

export const CABLE_FAULT_OPTIONS: { value: CableFault; label: string; shortLabel: string; severity: 'ok' | 'critical' | 'warning' }[] = [
  { value: 'none', label: 'NORMAL (Pins 1-8 OK — Soz)', shortLabel: 'Normal ulanish', severity: 'ok' },
  { value: 'open_pair_1_2', label: 'Uzilgan sim / Open Circuit (Pins 1-2 cut)', shortLabel: 'TX juftligi uzilgan', severity: 'critical' },
  { value: 'short_pair_3_6', label: 'Qisqa tutashuv / Short Circuit (Pins 3-6)', shortLabel: 'RX juftligi qisqa tutashgan', severity: 'critical' },
  { value: 'attenuation', label: "Kuchli so'nish / High Attenuation", shortLabel: 'Signal so\'nishi', severity: 'warning' },
  { value: 'cross_talk', label: 'Shovqin / Cross-Talk (NEXT/FEXT)', shortLabel: 'Elektromagnit shovqin', severity: 'warning' },
]

export const LOOPBACK_OPTIONS: { value: LoopbackMode; label: string; desc: string }[] = [
  { value: 'none', label: 'Normal (None)', desc: 'Oddiy ishlash rejimi, halqa yoq' },
  { value: 'internal', label: 'Internal Loopback', desc: 'PHY ichki halqasi: yuborilgan paketlar darhol RX ga qaytadi' },
  { value: 'remote', label: 'Remote Loopback', desc: 'Far-end halqa: tashqaridan kelgan signal orqaga qaytariladi' },
]

export const MDIX_OPTIONS: { value: MdixMode; label: string; desc: string }[] = [
  { value: 'auto', label: 'Auto-MDI/MDI-X', desc: 'TX/RX juftliklarini avtomatik moslashtirish (Crossover talab qilinmaydi)' },
  { value: 'mdi', label: 'MDI (Straight-Through)', desc: 'Standart togridan-togri interfeys' },
  { value: 'mdix', label: 'MDI-X (Crossover)', desc: 'Krossover interfeys (TX va RX orin almashgan)' },
]

export const BER_OPTIONS: { value: BerSimulation; label: string; desc: string; loss_bias: number }[] = [
  { value: '< 1.0e-12', label: '< 1.0e-12 (Optimal / Clean)', desc: 'Xatolik deyarli nolga teng (ideal mis/optika)', loss_bias: 0 },
  { value: '1.0e-9', label: '1.0e-9 (Sezilarli xato darajasi)', desc: 'Vaqti-vaqti bilan CRC xatolari va qayta uzatish', loss_bias: 0.1 },
  { value: '1.0e-5', label: '1.0e-5 (Kuchli buzilish / High BER)', desc: 'Kop sonli CRC/FCS xatoliklari, yuqori paket yoqotish', loss_bias: 2.5 },
]

export interface PinStatus {
  pin: number
  pair: '1-2' | '3-6' | '4-5' | '7-8'
  role: string
  color: string
  state: 'OK' | 'OPEN' | 'SHORT' | 'ATTENUATED' | 'NOISY'
}

export interface TdrDiagnosticResult {
  status: 'NORMAL' | 'OPEN_PAIR' | 'SHORT_CIRCUIT' | 'HIGH_ATTENUATION' | 'CROSS_TALK'
  statusText: string
  operstate: 'UP' | 'DOWN' | 'DEGRADED'
  impedance_ohm: number
  reflection_pct: number
  attenuation_db: number
  fault_distance_m: number | null
  pins: PinStatus[]
  healthy: boolean
}

/**
 * Standard pin definitions for EIA/TIA-568B color coding and roles
 */
export function getStandardPinout(): { pin: number; pair: '1-2' | '3-6' | '4-5' | '7-8'; role: string; color: string }[] {
  return [
    { pin: 1, pair: '1-2', role: 'TX+ (Transmit +)', color: '#ea580c' }, // Orange/White
    { pin: 2, pair: '1-2', role: 'TX- (Transmit -)', color: '#c2410c' }, // Orange
    { pin: 3, pair: '3-6', role: 'RX+ (Receive +)', color: '#16a34a' },  // Green/White
    { pin: 4, pair: '4-5', role: 'BI_D3+ (Bidirectional)', color: '#0284c7' }, // Blue
    { pin: 5, pair: '4-5', role: 'BI_D3- (Bidirectional)', color: '#0369a1' }, // Blue/White
    { pin: 6, pair: '3-6', role: 'RX- (Receive -)', color: '#15803d' },  // Green
    { pin: 7, pair: '7-8', role: 'BI_D4+ (Bidirectional)', color: '#78350f' }, // Brown/White
    { pin: 8, pair: '7-8', role: 'BI_D4- (Bidirectional)', color: '#451a03' }, // Brown
  ]
}

/**
 * Generates default MAC address according to NetLab device rules
 */
export function getDefaultMac(deviceId = 1, port = 1, deviceType = 'host'): string {
  const isL3 = ['host', 'laptop', 'workstation', 'tablet', 'server', 'iot', 'ipphone', 'smartphone', 'router'].includes(deviceType)
  if (isL3) {
    const b1 = ((deviceId >> 8) & 255).toString(16).padStart(2, '0')
    const b2 = (deviceId & 255).toString(16).padStart(2, '0')
    const b3 = (port & 255).toString(16).padStart(2, '0')
    return `00:00:00:${b1}:${b2}:${b3}`
  }
  return `00:00:00:00:01:${(port & 255).toString(16).padStart(2, '0')}`
}

/**
 * Validates IEEE 802 MAC address format
 */
export function validateMacAddress(mac: string): boolean {
  if (!mac || typeof mac !== 'string') return false
  const trimmed = mac.trim()
  const regex = /^([0-9A-Fa-f]{2}[:-]){5}([0-9A-Fa-f]{2})$/
  return regex.test(trimmed)
}

/**
 * Validates MTU value (Ethernet minimum 68 up to 9216 jumbo)
 */
export function validateMtu(mtu: number): boolean {
  return typeof mtu === 'number' && !isNaN(mtu) && mtu >= 68 && mtu <= 9216
}

/**
 * Builds full hardware configuration with defaults
 */
export function getDefaultHardwareConfig(
  deviceId = 1,
  port = 1,
  deviceType = 'host',
  linkParams?: { bw?: number; delay?: string; jitter?: string; loss?: number; queue?: number; qdisc?: string },
  existingHardware?: Partial<PortHardwareConfig>
): PortHardwareConfig {
  const defaultMac = getDefaultMac(deviceId, port, deviceType)
  const defaultBw = linkParams?.bw ?? 100
  let initialSpeed: SpeedOption = '1 Gbps'
  if (defaultBw >= 100000) initialSpeed = '100 Gbps'
  else if (defaultBw >= 40000) initialSpeed = '40 Gbps'
  else if (defaultBw >= 25000) initialSpeed = '25 Gbps'
  else if (defaultBw >= 10000) initialSpeed = '10 Gbps'
  else if (defaultBw >= 1000) initialSpeed = '1 Gbps'
  else if (defaultBw > 10) initialSpeed = '100 Mbps'
  else initialSpeed = '10 Mbps'

  const base: PortHardwareConfig = {
    speed: initialSpeed,
    duplex: 'full',
    mtu: 1500,
    mac: defaultMac,
    transceiver: '1000BASE-T RJ45',
    autoneg: true,
    bw: defaultBw,
    delay: linkParams?.delay || '1ms',
    jitter: linkParams?.jitter || '0ms',
    loss: linkParams?.loss || 0,
    queue: linkParams?.queue || 100,
    qdisc: (linkParams?.qdisc as QdiscAlgorithm) || 'fifo',
    cable_type: 'Cat6 UTP',
    cable_length_m: 15,
    cable_fault: 'none',
    loopback: 'none',
    eee: false,
    mdix: 'auto',
    ber: '< 1.0e-12',
  }

  if (!existingHardware) return base

  return {
    ...base,
    ...existingHardware,
    speed: (existingHardware.speed as SpeedOption) || base.speed,
    duplex: (existingHardware.duplex as DuplexOption) || base.duplex,
    mtu: typeof existingHardware.mtu === 'number' ? existingHardware.mtu : base.mtu,
    mac: existingHardware.mac ? existingHardware.mac.toLowerCase() : base.mac,
    transceiver: (existingHardware.transceiver as TransceiverOption) || base.transceiver,
    autoneg: existingHardware.autoneg !== undefined ? !!existingHardware.autoneg : base.autoneg,
    bw: typeof existingHardware.bw === 'number' ? existingHardware.bw : base.bw,
    delay: existingHardware.delay || base.delay,
    jitter: existingHardware.jitter || base.jitter,
    loss: typeof existingHardware.loss === 'number' ? existingHardware.loss : base.loss,
    queue: typeof existingHardware.queue === 'number' ? existingHardware.queue : base.queue,
    qdisc: (existingHardware.qdisc as QdiscAlgorithm) || base.qdisc,
    cable_type: (existingHardware.cable_type as CableType) || base.cable_type,
    cable_length_m: typeof existingHardware.cable_length_m === 'number' ? existingHardware.cable_length_m : base.cable_length_m,
    cable_fault: (existingHardware.cable_fault as CableFault) || base.cable_fault,
    loopback: (existingHardware.loopback as LoopbackMode) || base.loopback,
    eee: existingHardware.eee !== undefined ? !!existingHardware.eee : base.eee,
    mdix: (existingHardware.mdix as MdixMode) || base.mdix,
    ber: (existingHardware.ber as BerSimulation) || base.ber,
  }
}

/**
 * Builds the sanitized REST API POST payload
 */
export function buildHardwareConfigPayload(config: PortHardwareConfig): Record<string, any> {
  const normMac = config.mac.trim().toLowerCase()
  const mtu = validateMtu(config.mtu) ? config.mtu : 1500
  const bw = Math.max(1, typeof config.bw === 'number' && !isNaN(config.bw) ? config.bw : 10)
  const loss = Math.min(100, Math.max(0, typeof config.loss === 'number' && !isNaN(config.loss) ? config.loss : 0))
  const queue = Math.max(1, typeof config.queue === 'number' && !isNaN(config.queue) ? config.queue : 50)

  return {
    speed: config.speed,
    duplex: config.duplex,
    mtu,
    mac: normMac,
    transceiver: config.transceiver,
    autoneg: !!config.autoneg,
    bw,
    delay: config.delay.trim() || '1ms',
    jitter: config.jitter.trim() || '0ms',
    loss,
    queue,
    qdisc: config.qdisc,
    cable_type: config.cable_type,
    cable_length_m: Number(config.cable_length_m) || 15,
    cable_fault: config.cable_fault,
    loopback: config.loopback,
    eee: !!config.eee,
    mdix: config.mdix,
    ber: config.ber,
  }
}

/**
 * Time Domain Reflectometry (TDR) simulation mapping
 */
export function mapCableFaultToTdrStatus(
  fault: CableFault,
  lengthM = 15,
  cableType: CableType = 'Cat6 UTP'
): TdrDiagnosticResult {
  const standardPins = getStandardPinout()
  const isFiber = cableType.startsWith('Fiber')

  const baseAttenuationPer100m = cableType === 'Cat5e UTP' ? 22 : cableType === 'Cat6 UTP' ? 19.8 : cableType === 'Cat6A STP' ? 17.5 : cableType === 'Cat7' ? 15.0 : 3.0
  const normalAttenuation = parseFloat(((baseAttenuationPer100m * lengthM) / 100).toFixed(2))

  switch (fault) {
    case 'open_pair_1_2': {
      const faultDist = parseFloat((lengthM * 0.65).toFixed(1))
      return {
        status: 'OPEN_PAIR',
        statusText: `Uzilgan sim / Open Circuit (Pins 1-2 cut @ ${faultDist}m)`,
        operstate: 'DOWN',
        impedance_ohm: 9999, // Open circuit infinity
        reflection_pct: 100,
        attenuation_db: 99.9,
        fault_distance_m: faultDist,
        healthy: false,
        pins: standardPins.map((p) => ({
          ...p,
          state: p.pair === '1-2' ? 'OPEN' : 'OK',
        })),
      }
    }

    case 'short_pair_3_6': {
      const faultDist = parseFloat((lengthM * 0.42).toFixed(1))
      return {
        status: 'SHORT_CIRCUIT',
        statusText: `Qisqa tutashuv / Short Circuit (Pins 3-6 @ ${faultDist}m)`,
        operstate: 'DOWN',
        impedance_ohm: 0, // Short circuit 0 ohms
        reflection_pct: 94,
        attenuation_db: 85.0,
        fault_distance_m: faultDist,
        healthy: false,
        pins: standardPins.map((p) => ({
          ...p,
          state: p.pair === '3-6' ? 'SHORT' : 'OK',
        })),
      }
    }

    case 'attenuation': {
      return {
        status: 'HIGH_ATTENUATION',
        statusText: "Kuchli so'nish / High Attenuation (> 35 dB)",
        operstate: 'DEGRADED',
        impedance_ohm: 135,
        reflection_pct: 38,
        attenuation_db: Math.max(38.5, normalAttenuation * 3),
        fault_distance_m: lengthM,
        healthy: false,
        pins: standardPins.map((p) => ({
          ...p,
          state: 'ATTENUATED',
        })),
      }
    }

    case 'cross_talk': {
      return {
        status: 'CROSS_TALK',
        statusText: 'Shovqin / Cross-Talk (NEXT/FEXT inter-pair interference)',
        operstate: 'DEGRADED',
        impedance_ohm: 92,
        reflection_pct: 28,
        attenuation_db: normalAttenuation + 12.4,
        fault_distance_m: null,
        healthy: false,
        pins: standardPins.map((p) => ({
          ...p,
          state: 'NOISY',
        })),
      }
    }

    case 'none':
    default: {
      return {
        status: 'NORMAL',
        statusText: 'NORMAL (Pins 1-8 OK — Barcha juftliklar sogʻlom)',
        operstate: 'UP',
        impedance_ohm: isFiber ? 50 : 100, // Standard 100 ohm differential
        reflection_pct: 1.2,
        attenuation_db: normalAttenuation,
        fault_distance_m: null,
        healthy: true,
        pins: standardPins.map((p) => ({
          ...p,
          state: 'OK',
        })),
      }
    }
  }
}

/**
 * Calculates synthetic PHY register values (BMCR 0x00, BMSR 0x01, ANAR 0x04, etc.)
 */
export function getSimulatedPhyRegisters(config: PortHardwareConfig): {
  bmcrHex: string
  bmsrHex: string
  anarHex: string
  eeeHex: string
  loopbackActive: boolean
  linkActive: boolean
  autoNegComplete: boolean
} {
  // BMCR (Basic Mode Control Register 0x00)
  // Bit 15: Reset, Bit 14: Loopback, Bit 13: Speed LSB, Bit 12: Auto-Neg Enable, Bit 9: Restart AN, Bit 8: Duplex, Bit 6: Speed MSB
  let bmcr = 0x0000
  if (config.loopback === 'internal') bmcr |= 1 << 14
  if (config.autoneg) bmcr |= 1 << 12
  if (config.duplex === 'full') bmcr |= 1 << 8

  // BMSR (Basic Mode Status Register 0x01)
  // Bit 5: Auto-Neg Complete, Bit 3: Auto-Neg Ability, Bit 2: Link Status, Bit 1: Jabber, Bit 0: Extended Capability
  let bmsr = 0x0189
  const isDown = config.cable_fault === 'open_pair_1_2' || config.cable_fault === 'short_pair_3_6'
  if (!isDown) bmsr |= 1 << 2 // Link UP
  if (config.autoneg) {
    bmsr |= 1 << 3 // Auto-Neg ability
    if (!isDown) bmsr |= 1 << 5 // Auto-Neg complete
  }

  // ANAR (Auto-Negotiation Advertisement Register 0x04)
  const anar = config.autoneg ? 0x0de1 : 0x0000

  // EEE Control (Register 0x3C / MMD 3.0)
  const eeeVal = config.eee ? 0x0006 : 0x0000

  return {
    bmcrHex: '0x' + bmcr.toString(16).padStart(4, '0').toUpperCase(),
    bmsrHex: '0x' + bmsr.toString(16).padStart(4, '0').toUpperCase(),
    anarHex: '0x' + anar.toString(16).padStart(4, '0').toUpperCase(),
    eeeHex: '0x' + eeeVal.toString(16).padStart(4, '0').toUpperCase(),
    loopbackActive: config.loopback !== 'none',
    linkActive: !isDown,
    autoNegComplete: config.autoneg && !isDown,
  }
}
