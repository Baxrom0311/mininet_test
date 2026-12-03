/**
 * NetLab Global Internet Observatory & Architecture Engine
 * 
 * Comprehensive models, datasets, and calculators for:
 * 1. Root DNS Servers (13 Root letters A-M Anycast) & Recursive DNSSEC Resolver
 * 2. Global BGP & Autonomous Systems (Tier-1, Tier-2, Tier-3, IXPs, BGP Best Path, RPKI ROV)
 * 3. Subsea Fiber Cables & Optical Propagation Latency Matrix (200,000 km/s fiber speed)
 * 4. Global BGP Anycast Routing & Edge PoPs
 * 5. TLS 1.3 Handshake Cryptography Visualizer (ECDHE, X.509, AES-GCM)
 * 6. "Life of a Packet" 14-Step Timeline Architecture
 * 7. "Mini-Internet" Project Blueprint Generator
 */

import type { Project } from './types'

// ─── 1. DNS Ierarxiyasi & Root Anycast Datasets ───

export interface RootServerSpec {
  letter: string
  hostname: string
  operator: string
  operatorCountry: string
  ipv4: string
  ipv6: string
  anycastSites: number
  software: string
  asn: number
}

export const ROOT_SERVERS: RootServerSpec[] = [
  { letter: 'A', hostname: 'a.root-servers.net', operator: 'Verisign', operatorCountry: 'US', ipv4: '198.41.0.4', ipv6: '2001:503:ba3e::2:30', anycastSites: 42, software: 'BIND / NSD', asn: 19836 },
  { letter: 'B', hostname: 'b.root-servers.net', operator: 'USC-ISI', operatorCountry: 'US', ipv4: '199.9.14.201', ipv6: '2001:500:200::b', anycastSites: 6, software: 'BIND', asn: 394353 },
  { letter: 'C', hostname: 'c.root-servers.net', operator: 'Cogent Communications', operatorCountry: 'US', ipv4: '192.33.4.12', ipv6: '2001:500:2::c', anycastSites: 12, software: 'BIND', asn: 2149 },
  { letter: 'D', hostname: 'd.root-servers.net', operator: 'University of Maryland', operatorCountry: 'US', ipv4: '199.7.91.13', ipv6: '2001:500:2d::d', anycastSites: 178, software: 'NSD', asn: 10886 },
  { letter: 'E', hostname: 'e.root-servers.net', operator: 'NASA Ames Research Center', operatorCountry: 'US', ipv4: '192.203.230.10', ipv6: '2001:500:a8::e', anycastSites: 160, software: 'BIND', asn: 2152 },
  { letter: 'F', hostname: 'f.root-servers.net', operator: 'Internet Systems Consortium (ISC)', operatorCountry: 'US', ipv4: '192.5.5.241', ipv6: '2001:500:2f::f', anycastSites: 284, software: 'BIND / Knot', asn: 3557 },
  { letter: 'G', hostname: 'g.root-servers.net', operator: 'US Department of Defense (DISA)', operatorCountry: 'US', ipv4: '192.112.36.4', ipv6: '2001:500:12::d0d', anycastSites: 6, software: 'BIND', asn: 5927 },
  { letter: 'H', hostname: 'h.root-servers.net', operator: 'US Army Research Laboratory', operatorCountry: 'US', ipv4: '198.97.190.53', ipv6: '2001:500:1::53', anycastSites: 18, software: 'NSD', asn: 1508 },
  { letter: 'I', hostname: 'i.root-servers.net', operator: 'Netnod (Autonomica)', operatorCountry: 'SE', ipv4: '192.36.148.17', ipv6: '2001:7fe::53', anycastSites: 85, software: 'BIND', asn: 8674 },
  { letter: 'J', hostname: 'j.root-servers.net', operator: 'Verisign', operatorCountry: 'US', ipv4: '192.58.128.30', ipv6: '2001:503:c27::2:30', anycastSites: 195, software: 'Verisign Atlas', asn: 26415 },
  { letter: 'K', hostname: 'k.root-servers.net', operator: 'RIPE NCC', operatorCountry: 'NL', ipv4: '193.0.14.129', ipv6: '2001:7fd::1', anycastSites: 105, software: 'BIND / Knot / NSD', asn: 25152 },
  { letter: 'L', hostname: 'l.root-servers.net', operator: 'ICANN', operatorCountry: 'US', ipv4: '199.7.83.42', ipv6: '2001:500:9f::42', anycastSites: 184, software: 'Knot DNS', asn: 20144 },
  { letter: 'M', hostname: 'm.root-servers.net', operator: 'WIDE Project', operatorCountry: 'JP', ipv4: '202.12.27.33', ipv6: '2001:dc3::35', anycastSites: 32, software: 'BIND', asn: 7500 },
]

export interface TldSpec {
  tld: string
  registry: string
  countryOrType: string
  nameservers: string[]
  dnssec: boolean
  totalDomainsEst: string
}

export const TLD_REGISTRY: Record<string, TldSpec> = {
  uz: {
    tld: '.uz',
    registry: 'Single Integrator UZINFOCOM (ccTLD.uz)',
    countryOrType: 'Oʻzbekiston (ccTLD)',
    nameservers: ['ns1.cctld.uz (195.158.1.1)', 'ns2.cctld.uz (195.158.1.2)', 'ns3.cctld.uz (213.230.96.1)'],
    dnssec: true,
    totalDomainsEst: '125,000+',
  },
  com: {
    tld: '.com',
    registry: 'Verisign Global Registry Services',
    countryOrType: 'Tijoriy (gTLD)',
    nameservers: ['a.gtld-servers.net (192.5.6.30)', 'b.gtld-servers.net (192.33.14.30)', 'c.gtld-servers.net (192.26.92.30)'],
    dnssec: true,
    totalDomainsEst: '160,000,000+',
  },
  org: {
    tld: '.org',
    registry: 'Public Interest Registry (PIR)',
    countryOrType: 'Nodavlat tashkilotlar (gTLD)',
    nameservers: ['a0.org.afilias-nst.info', 'b0.org.afilias-nst.org'],
    dnssec: true,
    totalDomainsEst: '10,800,000+',
  },
  net: {
    tld: '.net',
    registry: 'Verisign Global Registry Services',
    countryOrType: 'Tarmoq infratuzilmasi (gTLD)',
    nameservers: ['a.gtld-servers.net', 'b.gtld-servers.net'],
    dnssec: true,
    totalDomainsEst: '13,000,000+',
  },
  io: {
    tld: '.io',
    registry: 'Identity Digital (Internet Computer Bureau)',
    countryOrType: 'Britaniya Hind okeani hududi / Texnologik',
    nameservers: ['a0.nic.io', 'b0.nic.io'],
    dnssec: true,
    totalDomainsEst: '1,500,000+',
  },
  edu: {
    tld: '.edu',
    registry: 'Educause',
    countryOrType: 'Oliy taʼlim muassasalari',
    nameservers: ['a.edu-servers.net', 'c.edu-servers.net'],
    dnssec: true,
    totalDomainsEst: '25,000+',
  },
}

export interface DnsTraceStep {
  stepIndex: number
  tier: 'STUB' | 'ROOT' | 'TLD' | 'AUTH' | 'DNSSEC'
  title: string
  server: string
  ip: string
  query: string
  responseType: 'REFERRAL' | 'ANSWER' | 'DNSSEC_VALIDATION'
  records: string[]
  dnssecStatus: 'VALID' | 'UNSIGNED' | 'INDETERMINATE'
  latencyMs: number
  details: string
}

export interface DnsTraceResult {
  domain: string
  qtype: string
  resolvedIp: string
  dnssecValidated: boolean
  totalLatencyMs: number
  steps: DnsTraceStep[]
  cached: boolean
}

export function traceDnsQuery(rawDomain: string, qtype: string = 'A'): DnsTraceResult {
  const domain = rawDomain.trim().toLowerCase().replace(/^https?:\/\//, '').replace(/\/.*$/, '')
  const parts = domain.split('.')
  const tldPart = parts[parts.length - 1] || 'com'
  const tldSpec = TLD_REGISTRY[tldPart] || TLD_REGISTRY.com
  const rootServer = ROOT_SERVERS[Math.floor(Math.random() * ROOT_SERVERS.length)]

  // Deterministic mock IP generator for domain
  let hash = 0
  for (let i = 0; i < domain.length; i++) {
    hash = (hash << 5) - hash + domain.charCodeAt(i)
    hash |= 0
  }
  const octet3 = Math.abs(hash % 250) + 1
  const octet4 = Math.abs((hash >> 8) % 250) + 1
  const resolvedIp = domain.includes('google')
    ? '142.250.185.206'
    : domain.includes('cloudflare')
    ? '104.16.132.229'
    : domain.includes('kun.uz')
    ? '195.158.24.11'
    : domain.includes('mit.edu')
    ? '18.18.23.45'
    : `198.51.${octet3}.${octet4}`

  const steps: DnsTraceStep[] = [
    {
      stepIndex: 1,
      tier: 'STUB',
      title: '1. Brauzer & Mahalliy Stub Resolver',
      server: 'Mahalliy Kesh & 127.0.0.53 (systemd-resolved)',
      ip: '127.0.0.53:53',
      query: `${domain} IN ${qtype}`,
      responseType: 'REFERRAL',
      records: ['Keshda yoʻq (CACHE MISS)', 'Rekursiv Resolverga uzatilmoqda: 1.1.1.1'],
      dnssecStatus: 'INDETERMINATE',
      latencyMs: 1.2,
      details: 'Klient operatsion tizimi DNS keshini tekshirdi, topilmadi. Soʻrov ISP/Publik rekursiv resolveriga yoʻnaltirildi.',
    },
    {
      stepIndex: 2,
      tier: 'ROOT',
      title: `2. Ildiz (Root Zone ".") Server Anycast`,
      server: `${rootServer.hostname} (${rootServer.operator})`,
      ip: `${rootServer.ipv4}:53`,
      query: `Q: ${domain} IN ${qtype} +EDNS0(buf=1232,DO=1)`,
      responseType: 'REFERRAL',
      records: [
        `Referral: .${tldPart} NS ${tldSpec.nameservers[0]}`,
        `Glue A: ${tldSpec.nameservers[0].split(' ')[0]} -> ${tldSpec.nameservers[0].match(/\((.*?)\)/)?.[1] || '192.5.6.30'}`,
        `DS Record: ${tldPart}. IN DS 19718 13 2 8ac... (Root KSK tomonidan imzolangan)`,
      ],
      dnssecStatus: 'VALID',
      latencyMs: 14.5,
      details: `13 Root Anycast klasteridan biri javob berdi. Root server butun domenni bilmaydi, lekin .${tldPart} TLD serverlariga yoʻnaltirdi (Referral).`,
    },
    {
      stepIndex: 3,
      tier: 'TLD',
      title: `3. Yuqori Darajali Domen (TLD .${tldPart}) Serveri`,
      server: `${tldSpec.nameservers[0].split(' ')[0]} (${tldSpec.registry})`,
      ip: tldSpec.nameservers[0].match(/\((.*?)\)/)?.[1] || '192.5.6.30',
      query: `Q: ${domain} IN ${qtype} +DO`,
      responseType: 'REFERRAL',
      records: [
        `Referral: ${domain}. NS ns1.${domain}.`,
        `Referral: ${domain}. NS ns2.${domain}.`,
        `DS: KeyTag=2371 Alg=13 Digest=0b72a4f... (TLD ZSK validatsiyasi)`,
      ],
      dnssecStatus: 'VALID',
      latencyMs: 28.4,
      details: `TLD Registraturi ushbu domenga javobgar Avtoritativ nom serverlarini (Authoritative Nameservers) taqdim etdi.`,
    },
    {
      stepIndex: 4,
      tier: 'AUTH',
      title: `4. Avtoritativ Nom Serveri (Authoritative NS)`,
      server: `ns1.${domain} (Avtoritativ Manba)`,
      ip: '203.0.113.53:53',
      query: `Q: ${domain} IN ${qtype}`,
      responseType: 'ANSWER',
      records: [
        `ANSWER: ${domain}. 300 IN ${qtype} ${resolvedIp}`,
        `RRSIG: ${domain}. IN RRSIG ${qtype} 13 2 300 (ECDSA P-256 Kriptografik Raqamli Imzo)`,
      ],
      dnssecStatus: 'VALID',
      latencyMs: 32.1,
      details: `Domen egasining serveri aniq IP manzilni (A yozuvini) va DNSSEC RRSIG imzosini taqdim etdi.`,
    },
    {
      stepIndex: 5,
      tier: 'DNSSEC',
      title: '5. DNSSEC Kriptografik Ishonch Zanjiri Tekshiruvi',
      server: 'Rekursiv Resolver Validatori (RFC 4033 / 4034 / 4035)',
      ip: '1.1.1.1 / Resolver Validator',
      query: `Validate Chain: Root Trust Anchor -> .${tldPart} DS -> ${domain} DNSKEY -> RRSIG`,
      responseType: 'DNSSEC_VALIDATION',
      records: [
        'ICANN Root Trust Anchor (KeyTag 20326) tasdiqlandi',
        `TLD DS hashi bilan mos tushdi (SHA-256)`,
        'RRSIG imzosi DNSKEY orqali muvaffaqiyatli tekshirildi (SECURE)',
      ],
      dnssecStatus: 'VALID',
      latencyMs: 4.8,
      details: 'DNS spoofing / kesh zaharlash (Cache Poisoning) xavfi yoʻq. Domen autentifikatsiyasi toʻliq isbotlandi.',
    },
  ]

  const totalLatencyMs = Number(steps.reduce((acc, s) => acc + s.latencyMs, 0).toFixed(1))

  return {
    domain,
    qtype,
    resolvedIp,
    dnssecValidated: true,
    totalLatencyMs,
    steps,
    cached: false,
  }
}

// ─── 2. Global BGP & Avtonom Tizimlar (AS) Datasets & Logic ───

export type AsTier = 'tier1' | 'tier2' | 'tier3' | 'hyperscaler'

export interface AsEntity {
  asn: number
  name: string
  tier: AsTier
  hq: string
  country: string
  peeringType: 'Transit Free' | 'Regional Transit' | 'Settlement-Free Peering' | 'Content Edge'
  prefixCount: number
  ixpPresence: string[]
  lookingGlass: string
  color: string
}

export const AS_ENTITIES: AsEntity[] = [
  // Tier-1 (Global Transit-Free Backbone)
  { asn: 3356, name: 'Lumen (Level 3)', tier: 'tier1', hq: 'Monroe, LA', country: 'US', peeringType: 'Transit Free', prefixCount: 950000, ixpPresence: ['AMS-IX', 'DE-CIX', 'LINX', 'Equinix Ashburn'], lookingGlass: 'https://lookingglass.centurylink.com', color: '#38bdf8' },
  { asn: 1299, name: 'Arelion (sobiq Telia)', tier: 'tier1', hq: 'Stockholm', country: 'SE', peeringType: 'Transit Free', prefixCount: 940000, ixpPresence: ['AMS-IX', 'DE-CIX', 'Netnod'], lookingGlass: 'https://lg.arelion.com', color: '#818cf8' },
  { asn: 174, name: 'Cogent Communications', tier: 'tier1', hq: 'Washington, DC', country: 'US', peeringType: 'Transit Free', prefixCount: 930000, ixpPresence: ['AMS-IX', 'DE-CIX', 'Equinix NY'], lookingGlass: 'https://cogentco.com/looking-glass', color: '#fb7185' },
  { asn: 2914, name: 'NTT Communications', tier: 'tier1', hq: 'Tokyo', country: 'JP', peeringType: 'Transit Free', prefixCount: 920000, ixpPresence: ['AMS-IX', 'JPNAP', 'HKIX', 'Equinix SG'], lookingGlass: 'https://www.gin.ntt.net/looking-glass', color: '#f43f5e' },
  { asn: 6939, name: 'Hurricane Electric', tier: 'tier1', hq: 'Fremont, CA', country: 'US', peeringType: 'Transit Free', prefixCount: 960000, ixpPresence: ['AMS-IX', 'DE-CIX', 'TAS-IX', 'LINX', 'HKIX'], lookingGlass: 'https://lg.he.net', color: '#fbbf24' },
  { asn: 6453, name: 'Tata Communications', tier: 'tier1', hq: 'Mumbai', country: 'IN', peeringType: 'Transit Free', prefixCount: 890000, ixpPresence: ['AMS-IX', 'DE-CIX', 'NIXI', 'SingIX'], lookingGlass: 'https://lg.tatacommunications.com', color: '#f97316' },

  // Tier-2 (Regional Transit & Backbone)
  { asn: 2852, name: 'UZTELECOM (Uzbektelecom JSC)', tier: 'tier2', hq: 'Toshkent', country: 'UZ', peeringType: 'Regional Transit', prefixCount: 650, ixpPresence: ['TAS-IX', 'UzIX', 'MSK-IX', 'DE-CIX'], lookingGlass: 'https://lg.uztelecom.uz', color: '#34d399' },
  { asn: 9002, name: 'RETN', tier: 'tier2', hq: 'London', country: 'GB', peeringType: 'Regional Transit', prefixCount: 45000, ixpPresence: ['DE-CIX', 'AMS-IX', 'MSK-IX', 'TAS-IX'], lookingGlass: 'https://lg.retn.net', color: '#2dd4bf' },
  { asn: 12389, name: 'Rostelecom', tier: 'tier2', hq: 'Moskva', country: 'RU', peeringType: 'Regional Transit', prefixCount: 85000, ixpPresence: ['MSK-IX', 'DE-CIX', 'AMS-IX'], lookingGlass: 'https://lg.rostelecom.ru', color: '#a78bfa' },
  { asn: 3257, name: 'GTT Communications', tier: 'tier2', hq: 'McLean, VA', country: 'US', peeringType: 'Regional Transit', prefixCount: 180000, ixpPresence: ['AMS-IX', 'DE-CIX', 'LINX'], lookingGlass: 'https://lookingglass.gtt.net', color: '#c084fc' },

  // Hyperscalers & Content Providers
  { asn: 15169, name: 'Google LLC', tier: 'hyperscaler', hq: 'Mountain View, CA', country: 'US', peeringType: 'Content Edge', prefixCount: 1400, ixpPresence: ['AMS-IX', 'DE-CIX', 'TAS-IX', 'LINX', 'BBIX'], lookingGlass: 'https://isp.google.com', color: '#4ade80' },
  { asn: 13335, name: 'Cloudflare, Inc.', tier: 'hyperscaler', hq: 'San Francisco, CA', country: 'US', peeringType: 'Content Edge', prefixCount: 2200, ixpPresence: ['AMS-IX', 'DE-CIX', 'TAS-IX', 'LINX', 'IX.br'], lookingGlass: 'https://radar.cloudflare.com', color: '#f59e0b' },
  { asn: 16509, name: 'Amazon AWS', tier: 'hyperscaler', hq: 'Seattle, WA', country: 'US', peeringType: 'Content Edge', prefixCount: 4200, ixpPresence: ['AMS-IX', 'DE-CIX', 'Equinix Ashburn', 'LINX'], lookingGlass: 'https://aws.amazon.com', color: '#fb923c' },
]

export interface IxpSpec {
  id: string
  name: string
  city: string
  country: string
  peakTrafficTbps: number
  memberCount: number
  peeringLanIpv4: string
}

export const IXP_REGISTRY: IxpSpec[] = [
  { id: 'amsix', name: 'AMS-IX (Amsterdam Internet Exchange)', city: 'Amsterdam', country: 'NL', peakTrafficTbps: 12.8, memberCount: 920, peeringLanIpv4: '80.249.208.0/21' },
  { id: 'decix', name: 'DE-CIX Frankfurt', city: 'Frankfurt', country: 'DE', peakTrafficTbps: 16.6, memberCount: 1150, peeringLanIpv4: '80.81.192.0/21' },
  { id: 'tasix', name: 'TAS-IX / UzIX (Tashkent Internet Exchange)', city: 'Toshkent', country: 'UZ', peakTrafficTbps: 1.4, memberCount: 42, peeringLanIpv4: '195.158.0.0/23' },
  { id: 'linx', name: 'LINX (London Internet Exchange)', city: 'London', country: 'GB', peakTrafficTbps: 8.5, memberCount: 880, peeringLanIpv4: '195.66.224.0/22' },
  { id: 'hkix', name: 'HKIX (Hong Kong Internet Exchange)', city: 'Hong Kong', country: 'HK', peakTrafficTbps: 3.2, memberCount: 350, peeringLanIpv4: '202.40.160.0/21' },
]

export interface BgpPathCandidate {
  peerName: string
  peerAsn: number
  asPath: number[]
  localPref: number
  med: number
  origin: 'IGP' | 'EGP' | 'INCOMPLETE'
  type: 'eBGP' | 'iBGP'
  rpkiStatus: 'VALID' | 'INVALID' | 'NOT_FOUND'
  isBest?: boolean
  decisionReason?: string
}

/**
 * BGP RFC 4271 Best Path Selection Algorithm
 * Order of evaluation:
 * 1. RPKI validity (drop or penalize INVALID)
 * 2. Highest LOCAL_PREF (default 100)
 * 3. Shortest AS_PATH length
 * 4. Lowest Origin (IGP < EGP < INCOMPLETE)
 * 5. Lowest MED (Multi-Exit Discriminator)
 * 6. Prefer eBGP over iBGP
 */
export function calculateBgpBestPath(candidates: BgpPathCandidate[]): BgpPathCandidate[] {
  if (!candidates.length) return []

  const ranked = candidates.map((c) => ({ ...c }))

  // Sort according to BGP rules
  ranked.sort((a, b) => {
    // 1. RPKI check: VALID > NOT_FOUND > INVALID
    const rpkiScore = (s: string) => (s === 'VALID' ? 2 : s === 'NOT_FOUND' ? 1 : 0)
    if (rpkiScore(a.rpkiStatus) !== rpkiScore(b.rpkiStatus)) {
      return rpkiScore(b.rpkiStatus) - rpkiScore(a.rpkiStatus)
    }

    // 2. Highest LOCAL_PREF
    if (a.localPref !== b.localPref) {
      return b.localPref - a.localPref
    }

    // 3. Shortest AS_PATH
    if (a.asPath.length !== b.asPath.length) {
      return a.asPath.length - b.asPath.length
    }

    // 4. Lowest Origin
    const originScore = (o: string) => (o === 'IGP' ? 0 : o === 'EGP' ? 1 : 2)
    if (originScore(a.origin) !== originScore(b.origin)) {
      return originScore(a.origin) - originScore(b.origin)
    }

    // 5. Lowest MED
    if (a.med !== b.med) {
      return a.med - b.med
    }

    // 6. Prefer eBGP over iBGP
    if (a.type !== b.type) {
      return a.type === 'eBGP' ? -1 : 1
    }

    return 0
  })

  // Tag winner and reasons
  const winner = ranked[0]
  winner.isBest = true

  return ranked.map((item, idx) => {
    if (idx === 0) {
      item.isBest = true
      item.decisionReason = `🏆 GʻOLIB MARSHRUT: LOCAL_PREF=${item.localPref}, AS_PATH uzunligi=${item.asPath.length}, RPKI=${item.rpkiStatus}`
    } else {
      item.isBest = false
      if (item.rpkiStatus === 'INVALID') {
        item.decisionReason = '❌ RPKI ROV tekshiruvidan oʻtmadi (Route Hijack / Notoʻgʻri Origin AS)'
      } else if (item.localPref < winner.localPref) {
        item.decisionReason = `Past LOCAL_PREF (${item.localPref} < ${winner.localPref})`
      } else if (item.asPath.length > winner.asPath.length) {
        item.decisionReason = `Uzun AS_PATH (${item.asPath.length} hop > ${winner.asPath.length} hop)`
      } else if (item.med > winner.med) {
        item.decisionReason = `Yuqori MED qiymati (${item.med} > ${winner.med})`
      } else {
        item.decisionReason = 'Ikkinchi darajali zaxira yoʻl'
      }
    }
    return item
  })
}

// ─── 3. Suvosti Kabellari & Kechikish Hisoblagichi ───

export interface SubseaCableSpec {
  id: string
  name: string
  rfsYear: number
  lengthKm: number
  designCapacityTbps: number
  fiberPairs: number
  landingPoints: string[]
  owners: string[]
  technology: string
  description: string
}

export const SUBSEA_CABLES_CATALOG: SubseaCableSpec[] = [
  {
    id: 'marea',
    name: 'MAREA (Bilbao ↔ Virginia Beach)',
    rfsYear: 2018,
    lengthKm: 6605,
    designCapacityTbps: 200,
    fiberPairs: 8,
    landingPoints: ['Bilbao (Ispaniya)', 'Virginia Beach, VA (AQSH)'],
    owners: ['Microsoft', 'Meta (Facebook)', 'Telxius'],
    technology: 'Coherent 100G/400G DWDM, Open Cable Model',
    description: 'Shimoliy Atlantika boʻylab Janubiy Yevropa va AQSH sharqiy sohilini bogʻlovchi eng yuqori sigʻimli optik magistrallardan biri.',
  },
  {
    id: 'dunant',
    name: 'Dunant (Saint-Hilaire-de-Riez ↔ Virginia Beach)',
    rfsYear: 2020,
    lengthKm: 6600,
    designCapacityTbps: 250,
    fiberPairs: 12,
    landingPoints: ['Saint-Hilaire-de-Riez (Fransiya)', 'Virginia Beach, VA (AQSH)'],
    owners: ['Google'],
    technology: 'Space Division Multiplexing (SDM) 12-fiber-pair',
    description: 'Google tomonidan moliyalashtirilgan SDM arxitekturasidagi birinchi transatlantik kabel, har soniyada 250 Terabit uzatadi.',
  },
  {
    id: 'smw5',
    name: 'SEA-ME-WE-5 (Marseille ↔ Singapore)',
    rfsYear: 2017,
    lengthKm: 20000,
    designCapacityTbps: 24,
    fiberPairs: 3,
    landingPoints: ['Marseille (Fransiya)', 'Jeddah (Saudiya)', 'Djibouti', 'Mumbai (Hindiston)', 'Colombo (Shri Lanka)', 'Tuas (Singapur)'],
    owners: ['Konsorsium (Singtel, Orange, Telecom Italia Sparkle, 16 operatorlar)'],
    technology: '100G WDM Ultra-Long-Haul',
    description: 'Yevropa, Yaqin Sharq va Janubi-Sharqiy Osiyoni Qizil dengiz va Hind okeani orqali bogʻlaydigan 20,000 km lik ulkan magistral.',
  },
  {
    id: 'tat14',
    name: 'TAT-14 / Transatlantic Ring',
    rfsYear: 2001,
    lengthKm: 15428,
    designCapacityTbps: 9.6,
    fiberPairs: 4,
    landingPoints: ['Bude (Buyuk Britaniya)', 'Norden (Germaniya)', 'Katwijk (Niderlandiya)', 'Manasquan, NJ (AQSH)'],
    owners: ['TAT-14 Konsorsium (AT&T, BT, Deutsche Telekom, Orange)'],
    technology: 'Erbium-Doped Fiber Amplifier (EDFA) Ring',
    description: 'XXI asr boshidagi transatlantik internet poydevori. Hozirda yangi avlod kabellari bilan yangilangan.',
  },
  {
    id: 'faster',
    name: 'FASTER (Bandon, Oregon ↔ Chikura & Shima, Japan)',
    rfsYear: 2016,
    lengthKm: 9000,
    designCapacityTbps: 60,
    fiberPairs: 6,
    landingPoints: ['Bandon, OR (AQSH)', 'Chikura (Yaponiya)', 'Shima (Yaponiya)', 'Tamsui (Tayvan)'],
    owners: ['Google', 'China Mobile', 'China Telecom', 'KDDI', 'Singtel'],
    technology: 'Low-loss optical silica fiber with 100-wavelength channels',
    description: 'AQSH gʻarbiy sohillari va Osiyo oʻrtasidagi Tinch okeani boʻylab eng tezkor suvosti yoʻli.',
  },
  {
    id: 'ellalink',
    name: 'EllaLink (Sines ↔ Fortaleza)',
    rfsYear: 2021,
    lengthKm: 9300,
    designCapacityTbps: 100,
    fiberPairs: 4,
    landingPoints: ['Sines (Portugaliya)', 'Funchal (Madeira)', 'Praia (Kabo-Verde)', 'Fortaleza (Braziliya)'],
    owners: ['EllaLink Group'],
    technology: 'Direct Europe-South America low-latency DWDM',
    description: 'Shimoliy Amerika orqali aylanib oʻtmasdan toʻgʻridan-toʻgʻri Yevropa va Janubiy Amerikani bogʻlaydigan birinchi toʻgʻridan-toʻgʻri suvosti kabeli.',
  },
]

export interface CityLocation {
  id: string
  name: string
  country: string
  lat: number
  lon: number
  hubType: string
}

export const GLOBAL_CITIES: Record<string, CityLocation> = {
  tashkent: { id: 'tashkent', name: 'Toshkent', country: 'Oʻzbekiston', lat: 41.2995, lon: 69.2401, hubType: 'TAS-IX / UzIX Hub' },
  frankfurt: { id: 'frankfurt', name: 'Frankfurt', country: 'Germaniya', lat: 50.1109, lon: 8.6821, hubType: 'DE-CIX Yevropa Yuragi' },
  london: { id: 'london', name: 'London', country: 'Buyuk Britaniya', lat: 51.5074, lon: -0.1278, hubType: 'LINX & Transatlantic Landing' },
  new_york: { id: 'new_york', name: 'Nyu-York', country: 'AQSH', lat: 40.7128, lon: -74.006, hubType: 'Equinix Ashburn / NY Edge' },
  tokyo: { id: 'tokyo', name: 'Tokio', country: 'Yaponiya', lat: 35.6762, lon: 139.6503, hubType: 'JPNAP / Tinch Okeani Markazi' },
  singapore: { id: 'singapore', name: 'Singapur', country: 'Singapur', lat: 1.3521, lon: 103.8198, hubType: 'Janubiy Osiyo Megahabi' },
  sydney: { id: 'sydney', name: 'Sidney', country: 'Avstraliya', lat: -33.8688, lon: 151.2093, hubType: 'Okeaniya Markazi' },
}

export interface LatencyCalcResult {
  cityA: CityLocation
  cityB: CityLocation
  geodesicKm: number
  fiberRoutingKm: number
  speedKmPerSec: number
  propagationDelayOneWayMs: number
  edfaEquipmentDelayMs: number
  rttMs: number
  subseaPathSegments: string[]
  speedRatioOfLight: string
}

/**
 * Optik tolada yorug'lik tezligi:
 * c_vakuum = 299,792 km/s
 * Kvars shisha tolasining sinish ko'rsatkichi (refractive index) n ≈ 1.4682
 * Toladagi tezlik v = c / n ≈ 204,190 km/s (hisob-kitoblarda 200,000 km/s qabul qilinadi)
 * Har 1 km tola = 5.0 mikrosekund (0.005 ms) kechikish
 */
export function calculateGlobalLatency(cityAId: string, cityBId: string): LatencyCalcResult {
  const cityA = GLOBAL_CITIES[cityAId] || GLOBAL_CITIES.tashkent
  const cityB = GLOBAL_CITIES[cityBId] || GLOBAL_CITIES.frankfurt

  // Haversine geodesic distance
  const rad = Math.PI / 180
  const dLat = (cityB.lat - cityA.lat) * rad
  const dLon = (cityB.lon - cityA.lon) * rad
  const a =
    Math.sin(dLat / 2) * Math.sin(dLat / 2) +
    Math.cos(cityA.lat * rad) * Math.cos(cityB.lat * rad) * Math.sin(dLon / 2) * Math.sin(dLon / 2)
  const c = 2 * Math.atan2(Math.sqrt(a), Math.sqrt(1 - a))
  const geodesicKm = Math.round(6371 * c)

  // Real tolali marshrut tekis chiziq bo'lmaydi: aylanma ko'paytuvchi (detour factor) ~1.30-1.35x
  const fiberRoutingKm = Math.round(geodesicKm * 1.32)

  // Toladagi tezlik: 200,000 km/s (5 mikrosekund / km)
  const speedKmPerSec = 200000
  const propagationDelayOneWayMs = Number(((fiberRoutingKm / speedKmPerSec) * 1000).toFixed(2))

  // EDFA kuchaytirgichlar (har 80 km da ~5us) va router/IXP qatlamlaridagi switching navbat kechikishi (~2-6 ms)
  const edfaEquipmentDelayMs = Number((2.0 + (fiberRoutingKm / 1000) * 0.4).toFixed(2))

  // RTT = 2 * (bir tomonlama tarqalish + uskunalar)
  const rttMs = Number((2 * (propagationDelayOneWayMs + edfaEquipmentDelayMs)).toFixed(1))

  const subseaPathSegments: string[] = []
  if ((cityAId === 'tashkent' && cityBId === 'frankfurt') || (cityBId === 'tashkent' && cityAId === 'frankfurt')) {
    subseaPathSegments.push('Trans-Eurasian Terrestrial Silk Road (TASIM / RETN)')
  } else if (
    (cityAId === 'frankfurt' && cityBId === 'new_york') ||
    (cityBId === 'frankfurt' && cityAId === 'new_york') ||
    (cityAId === 'london' && cityBId === 'new_york') ||
    (cityBId === 'london' && cityAId === 'new_york')
  ) {
    subseaPathSegments.push('MAREA & Dunant Transatlantic Subsea Cables')
  } else if (
    (cityAId === 'new_york' && cityBId === 'tokyo') ||
    (cityBId === 'new_york' && cityAId === 'tokyo')
  ) {
    subseaPathSegments.push('US Transcontinental Fiber + FASTER Transpacific Cable')
  } else {
    subseaPathSegments.push('Global Hybrid Terrestrial-Subsea Backbone Route')
  }

  return {
    cityA,
    cityB,
    geodesicKm,
    fiberRoutingKm,
    speedKmPerSec,
    propagationDelayOneWayMs,
    edfaEquipmentDelayMs,
    rttMs,
    subseaPathSegments,
    speedRatioOfLight: '67% (c / 1.4682 ≈ 204,190 km/s)',
  }
}

// ─── 4. BGP Anycast & CDN Edge Demonstratori ───

export interface AnycastPop {
  id: string
  city: string
  country: string
  asn: number
  ipAnnounced: string
  capacityGbps: number
  lat: number
  lon: number
  active: boolean
}

export const ANYCAST_POPS_DATA: AnycastPop[] = [
  { id: 'tas', city: 'Toshkent', country: 'Oʻzbekiston', asn: 13335, ipAnnounced: '1.1.1.1', capacityGbps: 100, lat: 41.2995, lon: 69.2401, active: true },
  { id: 'fra', city: 'Frankfurt', country: 'Germaniya', asn: 13335, ipAnnounced: '1.1.1.1', capacityGbps: 800, lat: 50.1109, lon: 8.6821, active: true },
  { id: 'lon', city: 'London', country: 'Buyuk Britaniya', asn: 13335, ipAnnounced: '1.1.1.1', capacityGbps: 600, lat: 51.5074, lon: -0.1278, active: true },
  { id: 'sin', city: 'Singapur', country: 'Singapur', asn: 13335, ipAnnounced: '1.1.1.1', capacityGbps: 500, lat: 1.3521, lon: 103.8198, active: true },
  { id: 'tok', city: 'Tokio', country: 'Yaponiya', asn: 13335, ipAnnounced: '1.1.1.1', capacityGbps: 500, lat: 35.6762, lon: 139.6503, active: true },
  { id: 'nyc', city: 'Nyu-York', country: 'AQSH', lat: 40.7128, lon: -74.006, asn: 13335, ipAnnounced: '1.1.1.1', capacityGbps: 900, active: true },
  { id: 'sfo', city: 'San-Fransisko', country: 'AQSH', lat: 37.7749, lon: -122.4194, asn: 13335, ipAnnounced: '1.1.1.1', capacityGbps: 700, active: true },
  { id: 'syd', city: 'Sidney', country: 'Avstraliya', lat: -33.8688, lon: 151.2093, asn: 13335, ipAnnounced: '1.1.1.1', capacityGbps: 300, active: true },
]

export interface AnycastRoutingResult {
  clientLocation: string
  bestPop: AnycastPop
  bestRttMs: number
  allPopsWithLatency: Array<{
    pop: AnycastPop
    rttMs: number
    asHops: number
    status: 'OPTIMAL' | 'ALTERNATIVE' | 'OFFLINE'
  }>
  explanation: string
}

export function simulateAnycastRouting(
  clientCityKey: string,
  disabledPopIds: string[] = []
): AnycastRoutingResult {
  const client = GLOBAL_CITIES[clientCityKey] || GLOBAL_CITIES.tashkent

  const list: Array<{
    pop: AnycastPop
    rttMs: number
    asHops: number
    status: 'OPTIMAL' | 'ALTERNATIVE' | 'OFFLINE'
  }> = ANYCAST_POPS_DATA.map((p) => {
    const isOffline = disabledPopIds.includes(p.id)
    if (isOffline) {
      return { pop: { ...p, active: false }, rttMs: 9999, asHops: 99, status: 'OFFLINE' }
    }
    // Calculate distance
    const rad = Math.PI / 180
    const dLat = (p.lat - client.lat) * rad
    const dLon = (p.lon - client.lon) * rad
    const a =
      Math.sin(dLat / 2) * Math.sin(dLat / 2) +
      Math.cos(client.lat * rad) * Math.cos(p.lat * rad) * Math.sin(dLon / 2) * Math.sin(dLon / 2)
    const c = 2 * Math.atan2(Math.sqrt(a), Math.sqrt(1 - a))
    const km = Math.round(6371 * c * 1.32)
    const rtt = Math.max(1.8, Number(((km / 200000) * 1000 * 2 + 3.0).toFixed(1)))
    const hops = km < 500 ? 1 : km < 4000 ? 2 : 3
    return { pop: { ...p, active: true }, rttMs: rtt, asHops: hops, status: 'ALTERNATIVE' }
  })

  // Sort active by RTT
  const activeOnly = list.filter((x) => x.status !== 'OFFLINE').sort((a, b) => a.rttMs - b.rttMs)
  if (activeOnly.length > 0) {
    activeOnly[0].status = 'OPTIMAL'
  }

  const best = activeOnly[0] || list[0]

  return {
    clientLocation: `${client.name} (${client.country})`,
    bestPop: best.pop,
    bestRttMs: best.rttMs,
    allPopsWithLatency: list.sort((a, b) => a.rttMs - b.rttMs),
    explanation:
      disabledPopIds.includes('tas') && clientCityKey === 'tashkent'
        ? "⚠️ DIQQAT: Toshkent PoP oʻchirilgan (Failover). BGP Anycast avtomatik ravishda eng yaqin Frankfurt yoki Singapur PoP'iga yoʻnaltirdi!"
        : `BGP Anycast yagona 1.1.1.1 IP manzilini butun dunyo boʻylab eʼlon qiladi. Eng yaqin PoP: ${best.pop.city} (${best.rttMs} ms RTT).`,
  }
}

// ─── 5. TLS 1.3 Handshake & Kriptografiya Step Specs ───

export interface TlsStepSpec {
  step: number
  title: string
  sender: 'CLIENT' | 'SERVER'
  badgeText: string
  wireDetails: {
    protocol: string
    ciphers?: string[]
    keyShareGroup?: string
    publicKeyHex?: string
    sni?: string
    certificate?: string
    issuer?: string
    signatureAlg?: string
    trafficSecret?: string
  }
  summaryUz: string
  detailsUz: string
}

export const TLS_13_HANDSHAKE_STEPS: TlsStepSpec[] = [
  {
    step: 1,
    title: '1. Client Hello (1-RTT Boshlanishi)',
    sender: 'CLIENT',
    badgeText: 'Client -> Server',
    wireDetails: {
      protocol: 'TLS 1.3 (RFC 8446)',
      ciphers: ['TLS_AES_128_GCM_SHA256', 'TLS_AES_256_GCM_SHA384', 'TLS_CHACHA20_POLY1305_SHA256'],
      keyShareGroup: 'X25519 (Elliptic Curve Diffie-Hellman)',
      publicKeyHex: '3d 8f 12 a0 bc 4e 91 ff 20 ac 11 ... (32 bayt ECDHE kalit)',
      sni: 'secure.netlab.io (Server Name Indication)',
    },
    summaryUz: 'Mijoz qoʻllab-quvvatlaydigan shifrlash usullarini va oʻzining ochiq ECDH kalitini yuboradi.',
    detailsUz: 'Eski TLS 1.2 dan farqli oʻlaroq, TLS 1.3 da birinchi paketning oʻzidayoq ECDH kalit ulushi (Key Share) uzatiladi. Bu ulanish vaqtini 2-RTT dan 1-RTT gacha qisqartiradi.',
  },
  {
    step: 2,
    title: '2. Server Hello & Kalit Ulushi (ECDHE Key Share)',
    sender: 'SERVER',
    badgeText: 'Server -> Client',
    wireDetails: {
      protocol: 'TLS 1.3',
      ciphers: ['Tanlangan: TLS_AES_256_GCM_SHA384'],
      keyShareGroup: 'X25519 qabul qilindi',
      publicKeyHex: '7b 44 a8 99 2f c1 0e dd 33 19 88 ... (Server ECDHE ochiq kaliti)',
    },
    summaryUz: 'Server shifrlash algoritmini tanlaydi va oʻzining ECDH ochiq kalitini qaytaradi.',
    detailsUz: 'Ikkala tomon ham bir-birlarining ochiq kalitlarini oldi. Diffie-Hellman matematikasi orqali tarmoqda sirni uzatmasdan yagona umumiy maxfiy kalit (Shared Secret) hosil qilinadi.',
  },
  {
    step: 3,
    title: '3. Encrypted Extensions & Shifrlangan Kanal',
    sender: 'SERVER',
    badgeText: 'Shifrlangan Qism',
    wireDetails: {
      protocol: 'TLS 1.3 Handshake (Shifrlangan)',
      trafficSecret: 'HKDF-Extract + HKDF-Expand (Shared Secret -> Handshake Keys)',
    },
    summaryUz: 'Server qoʻshimcha parametrlarni shifrlangan holatda mijozga yuboradi.',
    detailsUz: 'TLS 1.3 da server sertifikati va barcha keyingi handshake xabarlari begona koʻzlardan toʻliq shifrlanadi (SNI dan tashqari maʼlumotlar yashirin).',
  },
  {
    step: 4,
    title: '4. Server Sertifikati (X.509) & Imzo Tekshiruvi',
    sender: 'SERVER',
    badgeText: 'Server -> Client',
    wireDetails: {
      protocol: 'X.509 v3 Certificate Chain',
      certificate: 'CN = secure.netlab.io (SAN: *.netlab.io)',
      issuer: 'Let\'s Encrypt / DigiCert Global Root G2',
      signatureAlg: 'ECDSA with P-384 / SHA-384',
    },
    summaryUz: 'Server oʻzining haqiqiyligini tasdiqlovchi X.509 sertifikat zanjiri va imzosini beradi.',
    detailsUz: 'Mijoz operatsion tizimi oʻzida mavjud ishonchli Root CA orqali server sertifikatini va vaqt muddatini (Not After) tekshiradi. Man-in-the-Middle hujumlari toʻliq bartaraf etiladi.',
  },
  {
    step: 5,
    title: '5. Server Finished & Transcript Integrity Hash',
    sender: 'SERVER',
    badgeText: 'Server -> Client',
    wireDetails: {
      protocol: 'TLS 1.3 Finished',
      trafficSecret: 'HMAC(Handshake Transcript, Handshake Key)',
    },
    summaryUz: 'Server hozirgacha boʻlgan barcha handshake xabarlari oʻzgartirilmaganligini HMAC bilan kafolatlaydi.',
    detailsUz: 'Transcript Hash butun ulanish xabarlarining butunligini tekshiradi.',
  },
  {
    step: 6,
    title: '6. Application Data (Shifrlangan Maʼlumotlar Oqimi)',
    sender: 'CLIENT',
    badgeText: 'Ikkala Tomonlama (Full Duplex)',
    wireDetails: {
      protocol: 'HTTP/2 yoki HTTP/3 (QUIC) over TLS 1.3',
      ciphers: ['AES-256-GCM (Galois/Counter Mode) simmetrik shifrlash'],
      trafficSecret: 'Har bir paketda 16 baytlik autentifikatsiya tegi (MAC) mavjud',
    },
    summaryUz: '1-RTT Handshake yakunlandi. Haqiqiy HTTP soʻrovlar va javoblar toʻliq shifrlangan holda uzatiladi.',
    detailsUz: 'Foydalanuvchi parollari, cookie fayllari va veb-sahifa tarkibi simmetrik AES-GCM shifrlash orqali sekundiga oʻnlab gigabit tezlikda apparat darajasida (AES-NI) shifrlanadi.',
  },
]

// ─── 6. "Life of a Packet" 14-Step Timeline Specs ───

export interface PacketJourneyHop {
  step: number
  titleUz: string
  subtitleUz: string
  location: string
  layer: 'L1' | 'L2' | 'L3' | 'L4' | 'L7'
  layerColor: string
  protocol: string
  deviceIcon: string
  delayMs: number
  headers: Record<string, string>
  payloadSnippet: string
  explanationUz: string
}

export const PACKET_JOURNEY_14_STEPS: PacketJourneyHop[] = [
  {
    step: 1,
    titleUz: '1. Brauzer Havolani Bosdi & URL Tahlil',
    subtitleUz: 'https://kun.uz/api/news URL parse qilindi',
    location: 'Foydalanuvchi Noutbuki / RAM',
    layer: 'L7',
    layerColor: 'text-amber-400',
    protocol: 'HTTPS / URL Parser',
    deviceIcon: 'laptop',
    delayMs: 0.2,
    headers: { Scheme: 'https', Host: 'kun.uz', Port: '443', Path: '/api/news' },
    payloadSnippet: 'GET /api/news HTTP/2\r\nHost: kun.uz\r\nUser-Agent: NetLab/2.0',
    explanationUz: 'Foydalanuvchi havolani bosganda, brauzer protokol (HTTPS), host (kun.uz) va portni (443) ajratib oladi va socket ochishni soʻraydi.',
  },
  {
    step: 2,
    titleUz: '2. DNS Nomini IP ga Oʻgirish (DNS Resolution)',
    subtitleUz: 'kun.uz -> 195.158.24.11',
    location: 'OS Resolver / Stub Resolver',
    layer: 'L7',
    layerColor: 'text-amber-400',
    protocol: 'DNS over UDP (Port 53)',
    deviceIcon: 'server',
    delayMs: 12.5,
    headers: { 'Query Type': 'A', Domain: 'kun.uz', 'Recursive Server': '1.1.1.1' },
    payloadSnippet: 'DNS Query -> Response: kun.uz A 195.158.24.11 (TTL 300s)',
    explanationUz: 'Tarmoq qatlami domen nomlarini tushunmaydi. Rekursiv DNS serveri kun.uz uchun 195.158.24.11 IP manzilini qaytaradi.',
  },
  {
    step: 3,
    titleUz: '3. Mahalliy ARP Soʻrovi (Default Gateway MAC)',
    subtitleUz: 'Who has 192.168.1.1? Tell 192.168.1.105',
    location: 'Mahalliy Wi-Fi / Ethernet',
    layer: 'L2',
    layerColor: 'text-emerald-400',
    protocol: 'ARP (Address Resolution Protocol)',
    deviceIcon: 'wifiap',
    delayMs: 0.8,
    headers: { 'Ethernet Type': '0x0806 (ARP)', 'Target IP': '192.168.1.1', 'Broadcast MAC': 'ff:ff:ff:ff:ff:ff' },
    payloadSnippet: 'ARP Request -> Reply: 192.168.1.1 is at 4c:5e:0c:88:21:aa',
    explanationUz: 'Paketni routerga yuborish uchun kompyuterga uning 2-qavat MAC manzili kerak. ARP jadvali orqali shlyuz MAC manzili olinadi.',
  },
  {
    step: 4,
    titleUz: '4. LAN Kommutatsiya (Switch Forwarding)',
    subtitleUz: 'Kommutator port 3 dan port 1 ga kadrni uzatmoqda',
    location: 'Uy/Ofis Kommutatori (Layer-2 Switch)',
    layer: 'L2',
    layerColor: 'text-emerald-400',
    protocol: 'Ethernet II (IEEE 802.3)',
    deviceIcon: 'switch',
    delayMs: 0.1,
    headers: { 'Source MAC': 'b4:2e:99:a1:42:01', 'Dest MAC': '4c:5e:0c:88:21:aa', 'VLAN ID': 'Untagged / 1' },
    payloadSnippet: '[Ethernet Preamble | Dest MAC | Src MAC | EtherType 0x0800 IPv4 | CRC32]',
    explanationUz: 'Kommutator MAC manzil jadvaliga (CAM table) qarab kadrni toʻgʻri portga uzatadi, xatolik yoʻqligini CRC tekshiradi.',
  },
  {
    step: 5,
    titleUz: '5. Uy Shlyuzi & NAT (Network Address Translation)',
    subtitleUz: 'SNAT: 192.168.1.105:54321 -> 213.230.98.54:41200',
    location: 'Uy Routeri (Wi-Fi Router)',
    layer: 'L3',
    layerColor: 'text-sky-400',
    protocol: 'IPv4 + NAPT',
    deviceIcon: 'router',
    delayMs: 0.4,
    headers: { 'Private IP': '192.168.1.105:54321', 'Public WAN IP': '213.230.98.54:41200', TTL: '64 -> 63' },
    payloadSnippet: 'NAT Translation Table: Entry created with 300s UDP/TCP timeout',
    explanationUz: 'Xususiy (RFC 1918) IP manzil global internetda marshrutlanmaydi. Router manzilni oʻzining ommaviy WAN IP manziliga oʻzgartiradi.',
  },
  {
    step: 6,
    titleUz: '6. ISP Optik Kirish Qatlami (GPON OLT / BNG)',
    subtitleUz: 'PPPoE / IPoE sessiyasi va VLAN 100 orqali agregatsiya',
    location: 'ISP Shahar Stansiyasi (BNG / BRAS)',
    layer: 'L2',
    layerColor: 'text-emerald-400',
    protocol: 'GPON / 10G-EPON + QinQ',
    deviceIcon: 'router',
    delayMs: 2.1,
    headers: { 'Outer VLAN': '100', 'Inner VLAN': '1024', BNG: 'AS2852-BNG-TASHKENT' },
    payloadSnippet: 'Optical GEM Frame: 1490nm Downstream / 1310nm Upstream TDMA slot',
    explanationUz: 'Paket optik tola (GPON) orqali provayderning BNG (Broadband Network Gateway) markaziga yetib keladi va hisob tekshiriladi.',
  },
  {
    step: 7,
    titleUz: '7. Magistral BGP Tranzit (Uztelecom AS2852)',
    subtitleUz: 'LPM qidiruvi orqali eng yaxshi eBGP yoʻl tanlanmoqda',
    location: 'Toshkent Yadrosi (Core Router MPLS)',
    layer: 'L3',
    layerColor: 'text-sky-400',
    protocol: 'BGP-4 / MPLS VPN',
    deviceIcon: 'router',
    delayMs: 3.5,
    headers: { 'Source IP': '213.230.98.54', 'Dest IP': '195.158.24.11', 'MPLS Label': '24105', TTL: '61' },
    payloadSnippet: 'BGP FIB Lookup: 195.158.24.0/24 via TAS-IX / Tier-1 Transit next-hop',
    explanationUz: 'Yadro marshrutizatori Longest Prefix Match (LPM) algoritmi yordamida paketni xalqaro magistralga yoʻnaltiradi.',
  },
  {
    step: 8,
    titleUz: '8. Transkontinental Optik Magistral (DWDM)',
    subtitleUz: 'Tolali kabelda 200,000 km/s tezlikda fotonlar harakati',
    location: 'Quruqlikdagi & Suvosti Tolasi (Trans-Eurasia / Subsea)',
    layer: 'L1',
    layerColor: 'text-slate-400',
    protocol: 'DWDM (Coherent 100G/400G Lambda)',
    deviceIcon: 'radio',
    delayMs: 24.8,
    headers: { Wavelength: '1550.12 nm (C-Band)', Modulation: '16-QAM', 'Span Length': '2400 km' },
    payloadSnippet: 'Optical Photons in Silica Glass (Total Internal Reflection n=1.468)',
    explanationUz: 'Paket yorugʻlik tezligining 67% tezligida minglab kilometrlik optik tola orqali uzatiladi. Har 80 km da EDFA kuchaytirgichlar signalni tiklaydi.',
  },
  {
    step: 9,
    titleUz: '9. Internet Almashinuv Nuqtasi (IXP Peering)',
    subtitleUz: 'DE-CIX / TAS-IX da settlement-free trafik almashinuvi',
    location: 'IXP Kommutatsiya Fabrikasi',
    layer: 'L2',
    layerColor: 'text-emerald-400',
    protocol: 'BGP Peering Fabric',
    deviceIcon: 'switch',
    delayMs: 1.2,
    headers: { IXP: 'DE-CIX / TAS-IX', 'Peering LAN': '100G Arista Fabric', 'BGP Peer': 'AS13335 / AS2852' },
    payloadSnippet: 'BGP eBGP Update: AS-Path length 1 hop, no transit fee paid',
    explanationUz: 'IXP maydonida ikkita mustaqil tarmoq oʻzaro toʻgʻridan-toʻgʻri bepul (Settlement-Free) maʼlumot almashadi.',
  },
  {
    step: 10,
    titleUz: '10. Maʼlumotlar Markazi Chegara Marshrutizatori',
    subtitleUz: 'DDoS filtrlash, RPKI tekshiruvi va ECMP balansi',
    location: 'DC Border / Edge Router',
    layer: 'L3',
    layerColor: 'text-sky-400',
    protocol: 'BGP Anycast / ECMP',
    deviceIcon: 'router',
    delayMs: 0.6,
    headers: { 'RPKI Status': 'VALID', 'Firewall Action': 'ALLOW', 'ECMP Paths': '4 redundant links' },
    payloadSnippet: 'ACL Filter: Passed syn-flood inspection and geo-routing policy',
    explanationUz: 'Chegara routeri kiberhujumlarni filtrlaydi va paketni ichki kommutatsiya markaziga uzatadi.',
  },
  {
    step: 11,
    titleUz: '11. 4-Qavat Yuklama Balansirovkasi (L4 Maglev / Katran)',
    subtitleUz: 'Consistent Hashing orqali mos serverni tanlash',
    location: 'Layer-4 Anycast Load Balancer',
    layer: 'L4',
    layerColor: 'text-purple-400',
    protocol: 'TCP / eBPF XDP Balancer',
    deviceIcon: 'server',
    delayMs: 0.3,
    headers: { '5-Tuple Hash': 'CRC32(SrcIP, SrcPort, DstIP, DstPort, TCP)', Backend: 'srv-worker-08' },
    payloadSnippet: 'eBPF / XDP: Kernel bypass packet forwarding in 800 nanoseconds',
    explanationUz: 'Maglev/Katran balansi bir soniyada millionlab ulanishlarni oʻnlab veb-serverlar orasida teng taqsimlaydi.',
  },
  {
    step: 12,
    titleUz: '12. Reverse Proxy & TLS 1.3 Yakunlash (Envoy / NGINX)',
    subtitleUz: 'AES-256-GCM shifrni yechish va HTTP/2 demultiplekslash',
    location: 'Edge Reverse Proxy',
    layer: 'L7',
    layerColor: 'text-amber-400',
    protocol: 'TLS 1.3 + HTTP/2',
    deviceIcon: 'server',
    delayMs: 1.5,
    headers: { 'TLS Status': 'Decrypted', 'Stream ID': '1', 'Method': 'GET', Path: '/api/news' },
    payloadSnippet: 'Decrypted HTTP Headers: Accept: application/json, Authorization: Bearer ...',
    explanationUz: 'Proxy shifrlangan paketni yechadi, xavfsizlik sertifikatini tekshiradi va ichki mikroxizmatga yoʻnaltiradi.',
  },
  {
    step: 13,
    titleUz: '13. Origin Veb-Ilova & Maʼlumotlar Bazasi (Backend)',
    subtitleUz: 'SQL soʻrovi bajarildi va JSON javob shakllantirildi',
    location: 'Ilova Serveri (Node.js / Go / PostgreSQL)',
    layer: 'L7',
    layerColor: 'text-amber-400',
    protocol: 'HTTP Application Logic',
    deviceIcon: 'server',
    delayMs: 8.4,
    headers: { 'Status Code': '200 OK', 'Content-Type': 'application/json', 'Cache-Control': 'max-age=60' },
    payloadSnippet: '{"status":"success","data":[{"id":1,"title":"O\'zbekistonda yangi optik liniyalar..."}]}',
    explanationUz: 'Veb-ilova bazadan kerakli yangiliklarni oldi, JSON javob tuzdi va mijozga qaytarish uchun javob oqimini yaratdi.',
  },
  {
    step: 14,
    titleUz: '14. Javob Oqimi Mijoz Brauzeriga Qaytdi (Render)',
    subtitleUz: '200 OK paketi qaytib keldi va veb-sahifa ekranda chizildi',
    location: 'Foydalanuvchi Ekrani / DOM Render',
    layer: 'L7',
    layerColor: 'text-amber-400',
    protocol: 'DOM Painting & JS Execution',
    deviceIcon: 'laptop',
    delayMs: 25.1,
    headers: { 'Total RTT': '79.2 ms', 'Page Status': 'Complete', TTFB: '54.1 ms' },
    payloadSnippet: 'HTML/DOM Tree updated. News list displayed to user in 80ms.',
    explanationUz: 'Paket teskari yoʻl orqali noutbukka yetib keldi. Brauzer JSON javobni qabul qilib, foydalanuvchiga veb-sahifani chizib koʻrsatdi!',
  },
]

// ─── 7. "Mini-Internet" Loyiha Shablonini Generatsiya Qilish ───

export function generateMiniInternetProject(): Project {
  return {
    version: 1,
    name: 'mini_internet_observatory',
    notes: 'Mini-Internet: DNS Root, Tier-1 AS3356, ISP AS2852, TAS-IX, DE-CIX, Anycast CDN 1.1.1.1',
    meters_per_px: 1000,
    devices: {
      client_pc: {
        id: 1,
        type: 'host',
        x: 100,
        y: 280,
        config: { hostname: 'client_pc', role: 'host', ip: '192.168.1.100/24', gw: '192.168.1.1' },
      },
      home_router: {
        id: 2,
        type: 'router',
        x: 260,
        y: 280,
        config: { hostname: 'home_router', role: 'router', daemons: ['zebra'] },
      },
      isp_bng_uz: {
        id: 3,
        type: 'router',
        x: 440,
        y: 280,
        config: { hostname: 'isp_bng_uz', role: 'router', asn: 2852, daemons: ['zebra', 'bgpd'] },
      },
      tas_ix_peering: {
        id: 4,
        type: 'switch',
        x: 440,
        y: 140,
        config: { hostname: 'tas_ix_peering', role: 'switch' },
      },
      root_dns_server: {
        id: 5,
        type: 'server',
        x: 440,
        y: 20,
        config: { hostname: 'root_dns_server', role: 'dns', ip: '198.41.0.4/24' },
      },
      tier1_lumen_as3356: {
        id: 6,
        type: 'router',
        x: 640,
        y: 280,
        config: { hostname: 'tier1_lumen_as3356', role: 'router', asn: 3356, daemons: ['zebra', 'bgpd'] },
      },
      de_cix_frankfurt: {
        id: 7,
        type: 'switch',
        x: 640,
        y: 440,
        config: { hostname: 'de_cix_frankfurt', role: 'switch' },
      },
      cdn_edge_cloudflare: {
        id: 8,
        type: 'router',
        x: 840,
        y: 440,
        config: { hostname: 'cdn_edge_cloudflare', role: 'router', asn: 13335, daemons: ['zebra', 'bgpd'] },
      },
      origin_web_server: {
        id: 9,
        type: 'server',
        x: 840,
        y: 280,
        config: { hostname: 'origin_web_server', role: 'web', ip: '195.158.24.11/24' },
      },
    },
    links: {
      'client_pc:0-home_router:0': { a: { dev: 'client_pc', port: 0 }, b: { dev: 'home_router', port: 0 }, params: { bw: 1000, delay: '1ms', jitter: '0ms', loss: 0, queue: 100 } },
      'home_router:1-isp_bng_uz:0': { a: { dev: 'home_router', port: 1 }, b: { dev: 'isp_bng_uz', port: 0 }, params: { bw: 100, delay: '3ms', jitter: '0ms', loss: 0, queue: 100 } },
      'isp_bng_uz:1-tas_ix_peering:0': { a: { dev: 'isp_bng_uz', port: 1 }, b: { dev: 'tas_ix_peering', port: 0 }, params: { bw: 10000, delay: '1ms', jitter: '0ms', loss: 0, queue: 100 } },
      'tas_ix_peering:1-root_dns_server:0': { a: { dev: 'tas_ix_peering', port: 1 }, b: { dev: 'root_dns_server', port: 0 }, params: { bw: 1000, delay: '1ms', jitter: '0ms', loss: 0, queue: 100 } },
      'isp_bng_uz:2-tier1_lumen_as3356:0': { a: { dev: 'isp_bng_uz', port: 2 }, b: { dev: 'tier1_lumen_as3356', port: 0 }, params: { bw: 10000, delay: '25ms', jitter: '1ms', loss: 0, queue: 200 } },
      'tier1_lumen_as3356:1-de_cix_frankfurt:0': { a: { dev: 'tier1_lumen_as3356', port: 1 }, b: { dev: 'de_cix_frankfurt', port: 0 }, params: { bw: 100000, delay: '1ms', jitter: '0ms', loss: 0, queue: 500 } },
      'de_cix_frankfurt:1-cdn_edge_cloudflare:0': { a: { dev: 'de_cix_frankfurt', port: 1 }, b: { dev: 'cdn_edge_cloudflare', port: 0 }, params: { bw: 100000, delay: '1ms', jitter: '0ms', loss: 0, queue: 500 } },
      'tier1_lumen_as3356:2-origin_web_server:0': { a: { dev: 'tier1_lumen_as3356', port: 2 }, b: { dev: 'origin_web_server', port: 0 }, params: { bw: 10000, delay: '5ms', jitter: '0ms', loss: 0, queue: 200 } },
    },
    p4_programs: {},
    controllers: {},
    scenarios: {},
  }
}
