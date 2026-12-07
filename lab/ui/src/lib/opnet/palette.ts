/**
 * OPNET-like object palette: node models grouped by vendor/category, link models grouped by technology.
 * Honest scope: NetLab devices are generic Linux/FRR/OVS nodes; a "model" here is a label stored in
 * config.opnet_model plus the closest NetLab device type. Link data rates are the standard line rates
 * of the named OPNET link models (doc 03 sec 1.5); propagation delay is a NetLab default, not OPNET's.
 */
import type { PaletteLinkModel, PaletteNodeModel } from './types.js'

const R = (id: string, vendor: string, label: string, category: string, note = ''): PaletteNodeModel => ({ id, vendor, label, category, type: 'router', config: { opnet_model: label }, note })
const S = (id: string, vendor: string, label: string, category: string, note = ''): PaletteNodeModel => ({ id, vendor, label, category, type: 'switch', config: { opnet_model: label }, note })

export const NODE_MODELS: PaletteNodeModel[] = [
  R('cs7507', 'Cisco', 'CS_7507', 'Routers', 'Cisco 7507 (OPNET CS_7507_7s_a_e6_fe2_fr4_sl4_tr4): realised as an FRR router'),
  R('cs7206', 'Cisco', 'CS_7206', 'Routers', 'Cisco 7206 VXR: FRR router'),
  R('cs12008', 'Cisco', 'CS_12008', 'Routers', 'Cisco 12008 GSR: FRR router'),
  R('cs2621', 'Cisco', 'CS_2621', 'Routers', 'Cisco 2621: FRR router'),
  S('cs6509', 'Cisco', 'CS_6509', 'Switches', 'Catalyst 6509: OVS switch'),
  S('cs3560g', 'Cisco', 'CS_3560G', 'Switches', 'Catalyst 3560G: OVS switch'),
  R('jnm10', 'Juniper', 'JN_M10', 'Routers', 'Juniper M10: FRR router'),
  R('jnt640', 'Juniper', 'JN_T640', 'Routers', 'Juniper T640: FRR router'),
  S('hp6s', 'HP', 'HP_6s_switch', 'Switches', 'HP ProCurve-class switch: OVS switch'),
  S('fdbgi', 'Foundry', 'FD_BGI15000', 'Switches', 'Foundry BigIron: OVS switch'),
  S('exalp', 'Extreme', 'EX_Alpine3808', 'Switches', 'Extreme Alpine: OVS switch'),
  { id: 'gen_eth_gtwy', vendor: 'Generic', label: 'ethernet4_slip8_gtwy', category: 'Routers', type: 'router', config: { opnet_model: 'ethernet4_slip8_gtwy' }, note: 'Generic gateway' },
  { id: 'gen_eth_br', vendor: 'Generic', label: 'ethernet2_bridge', category: 'Switches', type: 'switch', config: { opnet_model: 'ethernet2_bridge' }, note: 'Generic Ethernet bridge' },
  { id: 'gen_p4', vendor: 'Generic', label: 'p4_switch (NetLab)', category: 'Switches', type: 'p4switch', config: { opnet_model: 'p4_switch' }, note: 'BMv2 P4 switch (NetLab-native)' },
  { id: 'gen_sdn', vendor: 'Generic', label: 'sdn_router (NetLab)', category: 'Routers', type: 'sdnrouter', config: { opnet_model: 'sdn_router' }, note: 'Ryu-controlled router (NetLab-native)' },
  { id: 'gen_wkstn', vendor: 'Generic', label: 'ethernet_wkstn', category: 'End systems', type: 'workstation', config: { opnet_model: 'ethernet_wkstn' }, note: 'Workstation' },
  { id: 'gen_server', vendor: 'Generic', label: 'ethernet_server', category: 'End systems', type: 'server', config: { opnet_model: 'ethernet_server' }, note: 'Server' },
  { id: 'gen_host', vendor: 'Generic', label: 'Sm_Int_wkstn', category: 'End systems', type: 'host', config: { opnet_model: 'Sm_Int_wkstn' }, note: 'Simple host' },
  { id: 'gen_phone', vendor: 'Generic', label: 'ip_phone', category: 'End systems', type: 'ipphone', config: { opnet_model: 'ip_phone' }, note: 'IP phone' },
  { id: 'gen_ap', vendor: 'Generic', label: 'wlan_ethernet_router (AP)', category: 'Wireless', type: 'wifiap', config: { opnet_model: 'wlan_ap' }, note: 'Wi-Fi access point' },
  { id: 'gen_mobile', vendor: 'Generic', label: 'wlan_wkstn (mobile)', category: 'Wireless', type: 'smartphone', config: { opnet_model: 'wlan_wkstn' }, note: 'Wi-Fi station' },
]

const L = (id: string, label: string, category: string, bw: number, note = ''): PaletteLinkModel => ({ id, label, category, bw, delay: '1ms', note })

export const LINK_MODELS: PaletteLinkModel[] = [
  L('10BaseT', '10BaseT', 'Ethernet', 10),
  L('100BaseT', '100BaseT', 'Ethernet', 100),
  L('1000BaseX', '1000BaseX', 'Ethernet', 1000),
  L('10Gbps', '10Gbps_Ethernet', 'Ethernet', 10000),
  L('PPP_DS0', 'PPP_DS0', 'PPP serial', 0.064),
  L('PPP_DS1', 'PPP_DS1 (T1)', 'PPP serial', 1.544),
  L('PPP_E1', 'PPP_E1', 'PPP serial', 2.048),
  L('PPP_E3', 'PPP_E3', 'PPP serial', 34.368),
  L('PPP_DS3', 'PPP_DS3 (T3)', 'PPP serial', 44.736),
  L('PPP_OC3', 'PPP_SONET_OC3', 'PPP serial', 155.52),
  L('PPP_OC12', 'PPP_SONET_OC12', 'PPP serial', 622.08),
  L('PPP_OC48', 'PPP_SONET_OC48', 'PPP serial', 2488.32),
  L('PPP_56K', 'PPP_56K', 'Dial-up', 0.056),
  L('wifi', 'Wi-Fi link (NetLab radio model)', 'Wireless', 100, 'Rate is derived from the Wi-Fi model at run time; sets medium=wifi'),
]

export const nodeCategories = (): string[] => [...new Set(NODE_MODELS.map((m) => m.vendor))]
export const linkCategories = (): string[] => [...new Set(LINK_MODELS.map((m) => m.category))]
export const linkModelById = (id: string | undefined) => LINK_MODELS.find((m) => m.id === id)
/** LinkParams patch for a link model */
export const linkParamsOf = (m: PaletteLinkModel) => ({ bw: m.bw, delay: m.delay, ...(m.id === 'wifi' ? { medium: 'wifi' as const } : {}) })
