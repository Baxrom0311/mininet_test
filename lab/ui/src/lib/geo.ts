/**
 * NetLab Geografik Xarita (Geo-Map) Kutubxonasi
 * 
 * - Dunyo va Markaziy Osiyo shaharlarining koordinatalari va AS/IXP metama'lumotlari
 * - Ekvirektangulyar va Merkator proyeksiyalari (lat/lon <-> Canvas X/Y)
 * - Haversine masofasi va shisha tolali optik kabel kechikishi (Speed of light in fiber c_fiber = 204,192 km/s)
 * - Suvosti (Subsea) va qit'alararo magistral tolalarning SVG yo'llari (Bézier egri chiziqlari)
 * - Subsea kabel uzilishi (Cable Cut) va BGP Anycast (1.1.1.1 / 8.8.8.8) algoritmlari
 * - Haqiqiy Internet loyiha shablonlari (O'zbekiston magistrali, Global Tier-1, FTTH GPON)
 */

import type { Project } from './types'

/** Shisha tolada (silica core n ≈ 1.4682) yorug'lik tezligi: c / 1.4682 ≈ 204,192 km/s (~4.897 µs/km) */
export const C_FIBER_KM_S = 204192

/** Yer radiusi (WGS-84 o'rtacha shar): 6,371 km */
export const EARTH_RADIUS_KM = 6371

/** Quruqlikdagi tolalarning yo'l / temiryo'l burilish koeffitsiyenti (Routing inflation factor) */
export const TERRESTRIAL_INFLATION = 1.28

/** Suvosti kabellarining qit'a shelf va okean qa'ri bo'ylab yotqizilish koeffitsiyenti */
export const SUBSEA_INFLATION = 1.35

export interface GeoPoint {
  lat: number
  lon: number
}

export type RegionKey =
  | 'central_asia'
  | 'europe'
  | 'north_america'
  | 'east_asia'
  | 'middle_east'
  | 'south_asia'
  | 'oceania'

export interface CityPreset extends GeoPoint {
  id: string
  name: string
  uzName: string
  country: string
  countryCode: string
  region: RegionKey
  asNumber?: string
  asName?: string
  ixp?: string
  color: string // Neon rang (masalan #10b981 Toshkent, #06b6d4 Frankfurt)
  tier?: 1 | 2 | 3
}

/** Dunyo va O'zbekiston / Markaziy Osiyo shaharlari ma'lumotlar bazasi */
export const CITY_PRESETS: Record<string, CityPreset> = {
  tashkent: {
    id: 'tashkent',
    name: 'Tashkent',
    uzName: 'Toshkent',
    country: "O'zbekiston",
    countryCode: 'UZ',
    lat: 41.2995,
    lon: 69.2401,
    region: 'central_asia',
    asNumber: 'AS28513',
    asName: 'UZTELECOM / UzIX',
    ixp: 'Tashkent-IX (UzIX)',
    color: '#10b981', // Neon Zumrad
    tier: 2,
  },
  samarkand: {
    id: 'samarkand',
    name: 'Samarkand',
    uzName: 'Samarqand',
    country: "O'zbekiston",
    countryCode: 'UZ',
    lat: 39.6542,
    lon: 66.9597,
    region: 'central_asia',
    asNumber: 'AS28513',
    asName: 'Uztelecom Samarqand',
    ixp: 'Samarkand Regional Node',
    color: '#34d399',
    tier: 3,
  },
  bukhara: {
    id: 'bukhara',
    name: 'Bukhara',
    uzName: 'Buxoro',
    country: "O'zbekiston",
    countryCode: 'UZ',
    lat: 39.7681,
    lon: 64.4556,
    region: 'central_asia',
    asNumber: 'AS28513',
    asName: 'Uztelecom Buxoro',
    ixp: 'Bukhara Regional Node',
    color: '#6ee7b7',
    tier: 3,
  },
  fergana: {
    id: 'fergana',
    name: 'Fergana',
    uzName: "Farg'ona",
    country: "O'zbekiston",
    countryCode: 'UZ',
    lat: 40.3842,
    lon: 71.7843,
    region: 'central_asia',
    asNumber: 'AS28513',
    asName: "Uztelecom Farg'ona Vodiysi",
    ixp: 'Fergana Valley Gateway',
    color: '#2dd4bf',
    tier: 3,
  },
  almaty: {
    id: 'almaty',
    name: 'Almaty',
    uzName: 'Olmaota',
    country: "Qozog'iston",
    countryCode: 'KZ',
    lat: 43.2389,
    lon: 76.8897,
    region: 'central_asia',
    asNumber: 'AS9198',
    asName: 'Kazakhtelecom',
    ixp: 'KazIX',
    color: '#38bdf8',
    tier: 2,
  },
  astana: {
    id: 'astana',
    name: 'Astana',
    uzName: 'Ostona',
    country: "Qozog'iston",
    countryCode: 'KZ',
    lat: 51.1694,
    lon: 71.4491,
    region: 'central_asia',
    asNumber: 'AS9198',
    asName: 'Kazakhtelecom Core',
    ixp: 'Astana-IX',
    color: '#60a5fa',
    tier: 2,
  },
  bishkek: {
    id: 'bishkek',
    name: 'Bishkek',
    uzName: 'Bishkek',
    country: "Qirg'iziston",
    countryCode: 'KG',
    lat: 42.8746,
    lon: 74.5698,
    region: 'central_asia',
    asNumber: 'AS24823',
    asName: 'Kyrgyztelecom',
    ixp: 'Bishkek-IX',
    color: '#818cf8',
    tier: 3,
  },
  dushanbe: {
    id: 'dushanbe',
    name: 'Dushanbe',
    uzName: 'Dushanbe',
    country: 'Tojikiston',
    countryCode: 'TJ',
    lat: 38.5598,
    lon: 68.7870,
    region: 'central_asia',
    asNumber: 'AS29076',
    asName: 'Tajiktelecom',
    ixp: 'Dushanbe-IX',
    color: '#a78bfa',
    tier: 3,
  },
  ashgabat: {
    id: 'ashgabat',
    name: 'Ashgabat',
    uzName: 'Ashxobod',
    country: 'Turkmaniston',
    countryCode: 'TM',
    lat: 37.9601,
    lon: 58.3261,
    region: 'central_asia',
    asNumber: 'AS20661',
    asName: 'Turkmentelecom',
    ixp: 'Ashgabat Node',
    color: '#c084fc',
    tier: 3,
  },
  moscow: {
    id: 'moscow',
    name: 'Moscow',
    uzName: 'Moskva',
    country: 'Rossiya',
    countryCode: 'RU',
    lat: 55.7558,
    lon: 37.6173,
    region: 'europe',
    asNumber: 'AS12389',
    asName: 'Rostelecom',
    ixp: 'MSK-IX (M9)',
    color: '#f43f5e',
    tier: 1,
  },
  frankfurt: {
    id: 'frankfurt',
    name: 'Frankfurt',
    uzName: 'Frankfurt',
    country: 'Germaniya',
    countryCode: 'DE',
    lat: 50.1109,
    lon: 8.6821,
    region: 'europe',
    asNumber: 'AS6695',
    asName: 'DE-CIX Frankfurt',
    ixp: 'DE-CIX (Europe No.1 IXP)',
    color: '#06b6d4', // Neon Moviy (Cyan)
    tier: 1,
  },
  amsterdam: {
    id: 'amsterdam',
    name: 'Amsterdam',
    uzName: 'Amsterdam',
    country: 'Niderlandiya',
    countryCode: 'NL',
    lat: 52.3676,
    lon: 4.9041,
    region: 'europe',
    asNumber: 'AS1299',
    asName: 'Arelion / Telia',
    ixp: 'AMS-IX',
    color: '#0ea5e9',
    tier: 1,
  },
  london: {
    id: 'london',
    name: 'London',
    uzName: 'London',
    country: 'Buyuk Britaniya',
    countryCode: 'GB',
    lat: 51.5074,
    lon: -0.1278,
    region: 'europe',
    asNumber: 'AS5459',
    asName: 'LINX / BT',
    ixp: 'LINX (London Internet Exchange)',
    color: '#38bdf8',
    tier: 1,
  },
  paris: {
    id: 'paris',
    name: 'Paris',
    uzName: 'Parij',
    country: 'Fransiya',
    countryCode: 'FR',
    lat: 48.8566,
    lon: 2.3522,
    region: 'europe',
    asNumber: 'AS3215',
    asName: 'Orange Tier-1',
    ixp: 'France-IX',
    color: '#22d3ee',
    tier: 1,
  },
  new_york: {
    id: 'new_york',
    name: 'New York',
    uzName: 'Nyu-York',
    country: 'AQSH',
    countryCode: 'US',
    lat: 40.7128,
    lon: -74.0060,
    region: 'north_america',
    asNumber: 'AS3356',
    asName: 'Lumen (Level 3) Tier-1',
    ixp: 'NYIIX / DE-CIX New York',
    color: '#f59e0b', // Neon Amber
    tier: 1,
  },
  ashburn: {
    id: 'ashburn',
    name: 'Ashburn',
    uzName: 'Ashburn (VA)',
    country: 'AQSH',
    countryCode: 'US',
    lat: 39.0438,
    lon: -77.4874,
    region: 'north_america',
    asNumber: 'AS13335',
    asName: 'Equinix DC1-DC15',
    ixp: 'Equinix Ashburn (70% World Internet Traffic)',
    color: '#fbbf24',
    tier: 1,
  },
  chicago: {
    id: 'chicago',
    name: 'Chicago',
    uzName: 'Chikago',
    country: 'AQSH',
    countryCode: 'US',
    lat: 41.8781,
    lon: -87.6298,
    region: 'north_america',
    asNumber: 'AS174',
    asName: 'Cogent Communications',
    ixp: 'Equinix Chicago',
    color: '#f97316',
    tier: 1,
  },
  los_angeles: {
    id: 'los_angeles',
    name: 'Los Angeles',
    uzName: 'Los-Anjeles',
    country: 'AQSH',
    countryCode: 'US',
    lat: 34.0522,
    lon: -118.2437,
    region: 'north_america',
    asNumber: 'AS3356',
    asName: 'One Wilshire Core',
    ixp: 'CoreSite Any2 California',
    color: '#ea580c',
    tier: 1,
  },
  seattle: {
    id: 'seattle',
    name: 'Seattle',
    uzName: 'Sietl',
    country: 'AQSH',
    countryCode: 'US',
    lat: 47.6062,
    lon: -122.3321,
    region: 'north_america',
    asNumber: 'AS2914',
    asName: 'NTT America Transpacific',
    ixp: 'SIX (Seattle Internet Exchange)',
    color: '#d97706',
    tier: 1,
  },
  tokyo: {
    id: 'tokyo',
    name: 'Tokyo',
    uzName: 'Tokio',
    country: 'Yaponiya',
    countryCode: 'JP',
    lat: 35.6762,
    lon: 139.6503,
    region: 'east_asia',
    asNumber: 'AS2914',
    asName: 'NTT Communications Tier-1',
    ixp: 'JPIX / BBIX Tokyo',
    color: '#a855f7', // Neon Binafsha (Purple)
    tier: 1,
  },
  singapore: {
    id: 'singapore',
    name: 'Singapore',
    uzName: 'Singapur',
    country: 'Singapur',
    countryCode: 'SG',
    lat: 1.3521,
    lon: 103.8198,
    region: 'east_asia',
    asNumber: 'AS4657',
    asName: 'Singtel / StarHub',
    ixp: 'SGIX (Singapore Internet Exchange)',
    color: '#ec4899', // Neon Pushti (Pink)
    tier: 1,
  },
  hong_kong: {
    id: 'hong_kong',
    name: 'Hong Kong',
    uzName: 'Gonkong',
    country: 'Xitoy (HK)',
    countryCode: 'HK',
    lat: 22.3193,
    lon: 114.1694,
    region: 'east_asia',
    asNumber: 'AS9269',
    asName: 'HKT / PCCW Global',
    ixp: 'HKIX',
    color: '#f43f5e',
    tier: 1,
  },
  sydney: {
    id: 'sydney',
    name: 'Sydney',
    uzName: 'Sidney',
    country: 'Avstraliya',
    countryCode: 'AU',
    lat: -33.8688,
    lon: 151.2093,
    region: 'oceania',
    asNumber: 'AS4637',
    asName: 'Telstra Global',
    ixp: 'NSW-IX / Megaport',
    color: '#8b5cf6',
    tier: 1,
  },
  dubai: {
    id: 'dubai',
    name: 'Dubai',
    uzName: 'Dubay',
    country: 'BAA',
    countryCode: 'AE',
    lat: 25.2048,
    lon: 55.2708,
    region: 'middle_east',
    asNumber: 'AS5384',
    asName: 'Emirates Telecom (du)',
    ixp: 'UAE-IX Dubai Datamena',
    color: '#eab308',
    tier: 1,
  },
  mumbai: {
    id: 'mumbai',
    name: 'Mumbai',
    uzName: 'Mumbay',
    country: 'Hindiston',
    countryCode: 'IN',
    lat: 19.0760,
    lon: 72.8777,
    region: 'south_asia',
    asNumber: 'AS4755',
    asName: 'Tata Communications Tier-1',
    ixp: 'Mumbai-IX (Extreme IX)',
    color: '#14b8a6',
    tier: 1,
  },
}

/** Shahar nomlari ro'yxati */
export const CITY_LIST = Object.values(CITY_PRESETS)

/** Haversine formulasiga asosan ikki GPS nuqta orasidagi masofani hisoblash (km) */
export function haversineDistance(
  lat1: number,
  lon1: number,
  lat2: number,
  lon2: number
): number {
  const rad = Math.PI / 180
  const dLat = (lat2 - lat1) * rad
  const dLon = (lon2 - lon1) * rad
  const phi1 = lat1 * rad
  const phi2 = lat2 * rad

  const a =
    Math.sin(dLat / 2) * Math.sin(dLat / 2) +
    Math.cos(phi1) * Math.cos(phi2) * Math.sin(dLon / 2) * Math.sin(dLon / 2)
  const c = 2 * Math.atan2(Math.sqrt(a), Math.sqrt(1 - a))
  return EARTH_RADIUS_KM * c
}

export interface FiberMetrics {
  haversineKm: number
  cableKm: number
  oneWayMs: number
  rttMs: number
  formattedDelay: string
  formattedDistance: string
}

/**
 * Optik tolali kabel bo'yicha masofa va kechikish (Propagation delay) hisoblagich.
 * c_fiber = 204,192 km/s (~4.897 µs/km)
 */
export function calculateFiberMetrics(
  lat1: number,
  lon1: number,
  lat2: number,
  lon2: number,
  medium: 'terrestrial' | 'subsea' = 'terrestrial'
): FiberMetrics {
  const haversine = haversineDistance(lat1, lon1, lat2, lon2)
  const inflation = medium === 'subsea' ? SUBSEA_INFLATION : TERRESTRIAL_INFLATION
  const cableKm = Math.round(haversine * inflation)
  
  // Bir tomonlama kechikish: (cableKm / c_fiber) * 1000 ms
  const oneWayMs = (cableKm / C_FIBER_KM_S) * 1000
  const rttMs = oneWayMs * 2

  return {
    haversineKm: Math.round(haversine),
    cableKm,
    oneWayMs: Number(oneWayMs.toFixed(2)),
    rttMs: Number(rttMs.toFixed(1)),
    formattedDelay: `${rttMs.toFixed(1)} ms RTT`,
    formattedDistance: `${cableKm.toLocaleString()} km`,
  }
}

/**
 * Ekvirektangulyar proyeksiya: GPS (lat, lon) -> Canvas (x, y)
 * @param width Canvas kengligi (masalan 1000)
 * @param height Canvas balandligi (masalan 560)
 * @param bounds Ixtiyoriy hudud chegaralari (Central Asia zoom uchun)
 */
export function projectEquirectangular(
  lat: number,
  lon: number,
  width: number,
  height: number,
  bounds?: { minLat: number; maxLat: number; minLon: number; maxLon: number }
): { x: number; y: number } {
  if (bounds) {
    const lonRange = bounds.maxLon - bounds.minLon || 1
    const latRange = bounds.maxLat - bounds.minLat || 1
    const x = ((lon - bounds.minLon) / lonRange) * width
    const y = ((bounds.maxLat - lat) / latRange) * height
    return { x, y }
  }
  // Standart Dunyo Ekvirektangulyar
  const x = ((lon + 180) / 360) * width
  const y = ((90 - lat) / 180) * height
  return { x, y }
}

/**
 * Web Merkator proyeksiyasi: GPS (lat, lon) -> Canvas (x, y)
 * lat [-85°, 85°] oralig'ida qisiladi
 */
export function projectMercator(
  lat: number,
  lon: number,
  width: number,
  height: number
): { x: number; y: number } {
  const clampedLat = Math.max(-85, Math.min(85, lat))
  const x = ((lon + 180) / 360) * width
  const latRad = (clampedLat * Math.PI) / 180
  const mercN = Math.log(Math.tan(Math.PI / 4 + latRad / 2))
  const maxMerc = Math.PI
  const normY = (1 - (mercN + maxMerc) / (2 * maxMerc))
  const y = normY * height
  return { x, y }
}

/** Canvas (x, y) koordinatasidan GPS (lat, lon) ga qaytarish */
export function unprojectEquirectangular(
  x: number,
  y: number,
  width: number,
  height: number,
  bounds?: { minLat: number; maxLat: number; minLon: number; maxLon: number }
): { lat: number; lon: number } {
  if (bounds) {
    const lon = bounds.minLon + (x / width) * (bounds.maxLon - bounds.minLon)
    const lat = bounds.maxLat - (y / height) * (bounds.maxLat - bounds.minLat)
    return { lat, lon }
  }
  const lon = (x / width) * 360 - 180
  const lat = 90 - (y / height) * 180
  return { lat, lon }
}

/** Xarita Ko'rish Rejimlari */
export type MapViewMode = 'world' | 'central_asia' | 'europe' | 'north_america'

export const MAP_VIEW_BOUNDS: Record<MapViewMode, { minLat: number; maxLat: number; minLon: number; maxLon: number } | undefined> = {
  world: undefined,
  central_asia: { minLat: 34, maxLat: 54, minLon: 48, maxLon: 86 },
  europe: { minLat: 35, maxLat: 62, minLon: -12, maxLon: 42 },
  north_america: { minLat: 22, maxLat: 56, minLon: -130, maxLon: -60 },
}

/** Suvosti va Xalqaro Optik Kabellar Strukturasi */
export interface SubseaCableData {
  id: string
  name: string
  code: string
  fromCity: string
  toCity: string
  medium: 'subsea' | 'terrestrial'
  distanceKm: number
  rttMs: number
  capacityTbps: number
  waypoints?: [number, number][] // [lat, lon] ocean straits waypoints
  status: 'operational' | 'cut' | 'degraded'
  alternateRouteId?: string
  alternatePathName?: string
  failoverRttMs?: number
  failoverReason?: string
  description?: string
}

/** Asosiy Xalqaro va O'zbekiston Subsea / Magistral Tolalar */
export const SUBSEA_CABLES: SubseaCableData[] = [
  {
    id: 'tat14',
    name: 'TAT-14 / Dunant (Transatlantic Subsea)',
    code: 'TAT-14',
    fromCity: 'new_york',
    toCity: 'london',
    medium: 'subsea',
    distanceKm: 6400,
    rttMs: 64.8,
    capacityTbps: 100,
    waypoints: [
      [41.5, -60.0],
      [47.0, -35.0],
      [50.5, -15.0],
    ],
    status: 'operational',
    alternateRouteId: 'transpacific_silkroad',
    alternatePathName: 'Transpacific FASTER + Silk Road overland',
    failoverRttMs: 212.5,
    failoverReason: "Atlantika suvosti tolasining uzilishi tufayli trafik Tinch okeani va Yevroosiyo orqali qayta yo'naltirildi",
    description: "Nyu-York va Londonni Shimoliy Atlantika okeani tubi orqali bog'lovchi 100 Tbps suvosti optik magistrali.",
  },
  {
    id: 'faster',
    name: 'FASTER / Pacific Light (Transpacific Subsea)',
    code: 'FASTER',
    fromCity: 'los_angeles',
    toCity: 'tokyo',
    medium: 'subsea',
    distanceKm: 9000,
    rttMs: 104.5,
    capacityTbps: 60,
    waypoints: [
      [36.0, -150.0],
      [38.0, 180.0],
      [37.0, 155.0],
    ],
    status: 'operational',
    alternateRouteId: 'tat14',
    alternatePathName: 'Transatlantic TAT-14 + SEA-ME-WE 5',
    failoverRttMs: 298.0,
    failoverReason: "Tinch okeani tolasining seysmik uzilishi tufayli trafik Atlantika va Hind okeani orqali yo'naltirildi",
    description: "AQSH G'arbiy qirg'og'i va Yaponiyani Tinch okeani tubi orqali bog'lovchi ultra-past kechikishli optik tizim.",
  },
  {
    id: 'silk_road',
    name: 'Trans-Eurasian Silk Road Fiber (TASIM)',
    code: 'SILK-ROAD',
    fromCity: 'tashkent',
    toCity: 'frankfurt',
    medium: 'terrestrial',
    distanceKm: 5100,
    rttMs: 46.8,
    capacityTbps: 40,
    waypoints: [
      [48.0, 52.0],
      [52.0, 30.0],
      [51.5, 18.0],
    ],
    status: 'operational',
    alternateRouteId: 'smw5_south',
    alternatePathName: 'Janubiy yo\'nalish (Olmaota ➔ Gonkong ➔ Singapur ➔ DE-CIX)',
    failoverRttMs: 184.2,
    failoverReason: "Shimoliy Yevroosiyo quruqlikdagi optik tolasining uzilishi tufayli BGP Janubiy Osiyo suvosti tolasiga o'tdi",
    description: "Toshkentdan Frankfurtgacha (DE-CIX) quruqlik orqali o'tuvchi yuqori tezlikdagi to'g'ridan-to'g'ri raqamli Ipak Yo'li magistrali.",
  },
  {
    id: 'smw5',
    name: 'SEA-ME-WE 5 (Qizil dengiz va Hind okeani)',
    code: 'SMW5',
    fromCity: 'frankfurt',
    toCity: 'singapore',
    medium: 'subsea',
    distanceKm: 19800,
    rttMs: 119.5,
    capacityTbps: 24,
    waypoints: [
      [36.0, 14.0], // O'rta Yer dengizi
      [27.0, 34.0], // Suvaysh / Qizil dengiz
      [14.0, 52.0], // Arab dengizi
      [8.0, 78.0],  // Hind okeani
      [4.0, 95.0],  // Malakka bo'g'ozi
    ],
    status: 'operational',
    alternateRouteId: 'silk_road',
    alternatePathName: 'Yevroosiyo quruqlik magistrali (TASIM / Silk Road)',
    failoverRttMs: 245.0,
    failoverReason: "Qizil dengizdagi kema langari sababli kabel uzildi. Trafik Markaziy Osiyo quruqlik magistraliga o'tdi",
    description: "Yevropa, Yaqin Sharq va Janubi-Sharqiy Osiyoni Qizil dengiz va Hind okeani orqali bog'lovchi 20,000 km suvosti magistrali.",
  },
  {
    id: 'uz_national_ring',
    name: "O'zbekiston Milliy Magistrali (Toshkent-Samarqand-Buxoro)",
    code: 'UZ-RING',
    fromCity: 'tashkent',
    toCity: 'samarkand',
    medium: 'terrestrial',
    distanceKm: 310,
    rttMs: 3.8,
    capacityTbps: 10,
    status: 'operational',
    alternateRouteId: 'uz_secondary',
    alternatePathName: "Zaxira Farg'ona / Jizzax xalqasi",
    failoverRttMs: 8.4,
    failoverReason: "Birlamchi Toshkent-Samarqand optik magistralidagi nosozlik sababli trafik zaxira xalqaga o'tdi",
    description: "UZTELECOM milliy DWDM optik xalqasi (Toshkent ⟷ Samarqand ⟷ Buxoro).",
  },
  {
    id: 'tashkent_almaty',
    name: 'Toshkent — Olmaota Magistrali (Uztelecom ⟷ Kazakhtelecom)',
    code: 'UZ-KZ',
    fromCity: 'tashkent',
    toCity: 'almaty',
    medium: 'terrestrial',
    distanceKm: 810,
    rttMs: 11.2,
    capacityTbps: 20,
    status: 'operational',
    alternateRouteId: 'silk_road',
    alternatePathName: 'Bishkek / Taraz orqali zaxira tranzit',
    failoverRttMs: 24.6,
    failoverReason: "Chegara optik tolasining uzilishi tufayli BGP zaxira Qirg'iziston tranzitiga o'tdi",
    description: "O'zbekiston va Qozog'iston milliy operatorlari orasidagi xalqaro chegara magistrali.",
  },
]

/**
 * Xaritada ikkita nuqta orasida silliq egri Bézier arki (SVG Path d="") generatsiyasi.
 */
export function generateCurvedGeoPath(
  p1: { x: number; y: number },
  p2: { x: number; y: number },
  curvature = 0.2,
  waypoints?: { x: number; y: number }[]
): string {
  if (waypoints && waypoints.length > 0) {
    let d = `M ${p1.x.toFixed(1)},${p1.y.toFixed(1)}`
    let prev = p1
    for (const w of waypoints) {
      const mx = (prev.x + w.x) / 2
      const my = (prev.y + w.y) / 2 - 8
      d += ` Q ${mx.toFixed(1)},${my.toFixed(1)} ${w.x.toFixed(1)},${w.y.toFixed(1)}`
      prev = w
    }
    const mx = (prev.x + p2.x) / 2
    const my = (prev.y + p2.y) / 2 - 8
    d += ` Q ${mx.toFixed(1)},${my.toFixed(1)} ${p2.x.toFixed(1)},${p2.y.toFixed(1)}`
    return d
  }

  const dx = p2.x - p1.x
  const dy = p2.y - p1.y
  const dist = Math.hypot(dx, dy)
  if (dist < 1) return `M ${p1.x},${p1.y} L ${p2.x},${p2.y}`

  const nx = -dy / dist
  const ny = dx / dist

  // Egrilikni xarita qutblariga qarab yuqoriga yo'naltirish
  const midX = (p1.x + p2.x) / 2
  const midY = (p1.y + p2.y) / 2
  const offset = dist * curvature * (p1.x < p2.x ? -1 : 1)
  const cx = midX + nx * offset
  const cy = midY + ny * offset - Math.min(30, dist * 0.1)

  return `M ${p1.x.toFixed(1)},${p1.y.toFixed(1)} Q ${cx.toFixed(1)},${cy.toFixed(1)} ${p2.x.toFixed(1)},${p2.y.toFixed(1)}`
}

/** Anycast DNS / CDN Tugunlari Holati (1.1.1.1 va 8.8.8.8) */
export interface AnycastPopNode {
  cityId: string
  cityName: string
  ip: string
  asNumber: string
  provider: string
  active: boolean
  baseRttMs: number
}

export const ANYCAST_NODES: AnycastPopNode[] = [
  {
    cityId: 'tashkent',
    cityName: 'Toshkent Edge',
    ip: '1.1.1.1',
    asNumber: 'AS13335 (Cloudflare UzIX POP)',
    provider: 'Cloudflare / UzIX Peering',
    active: true,
    baseRttMs: 2.1,
  },
  {
    cityId: 'frankfurt',
    cityName: 'Frankfurt Edge',
    ip: '1.1.1.1',
    asNumber: 'AS13335 (Cloudflare DE-CIX)',
    provider: 'Cloudflare Frankfurt Core',
    active: true,
    baseRttMs: 48.4,
  },
  {
    cityId: 'singapore',
    cityName: 'Singapur Edge',
    ip: '1.1.1.1',
    asNumber: 'AS13335 (Cloudflare SGIX)',
    provider: 'Cloudflare Asia-Pacific',
    active: true,
    baseRttMs: 68.2,
  },
  {
    cityId: 'new_york',
    cityName: 'Nyu-York Edge',
    ip: '1.1.1.1',
    asNumber: 'AS13335 (Cloudflare NYIIX)',
    provider: 'Cloudflare North America',
    active: true,
    baseRttMs: 124.5,
  },
]

/** Anycast BGP tanlov algoritmi: eng yaqin faol POP tugunini topish */
export function resolveNearestAnycastPop(
  clientCityId: string,
  nodes: AnycastPopNode[] = ANYCAST_NODES
): { node: AnycastPopNode; rttMs: number; path: string[] } | null {
  const activeNodes = nodes.filter((n) => n.active)
  if (!activeNodes.length) return null

  const clientCity = CITY_PRESETS[clientCityId] || CITY_PRESETS.tashkent

  let bestNode = activeNodes[0]
  let minMetric = Infinity

  for (const n of activeNodes) {
    const popCity = CITY_PRESETS[n.cityId]
    if (!popCity) continue
    // Mahalliy shahar uchun 2ms, uzoq shaharlar uchun tola kechikishi
    const metrics = calculateFiberMetrics(clientCity.lat, clientCity.lon, popCity.lat, popCity.lon, 'terrestrial')
    const calculatedRtt = clientCityId === n.cityId ? n.baseRttMs : Math.max(n.baseRttMs, metrics.rttMs)
    if (calculatedRtt < minMetric) {
      minMetric = calculatedRtt
      bestNode = n
    }
  }

  const path = [clientCity.name, bestNode.cityName]

  return {
    node: bestNode,
    rttMs: Number(minMetric.toFixed(1)),
    path,
  }
}

/* ========================================================================= */
/*                      REAL INTERNET BLUEPRINTS                             */
/* ========================================================================= */

/**
 * 1. O'zbekiston Milliy Magistrali (UzIX + UZTELECOM)
 */
export function getUzbekistanBackboneBlueprint(): Project {
  return {
    version: 1,
    name: "uzbekistan_national_backbone",
    notes: "O'zbekiston Milliy Magistrali: UZTELECOM AS28513, UzIX Peering, viloyat tugunlari va Yevropa/Qozog'iston xalqaro tranzitlari.",
    meters_per_px: 500,
    devices: {
      r_uztel: {
        id: 101,
        type: 'router',
        x: 480,
        y: 220,
        config: {
          hostname: 'UZTEL-CORE-01',
          city: 'Tashkent',
          as_number: 'AS28513',
          daemons: ['ospfd', 'bgpd'],
          label: 'UZTELECOM AS28513 Core',
          desc: 'Milliy magistral operator bosh marshrutizatori',
        },
      },
      sw_uzix: {
        id: 102,
        type: 'switch',
        x: 480,
        y: 140,
        config: {
          hostname: 'UZIX-PEERING-LAN',
          city: 'Tashkent',
          label: 'Tashkent-IX (UzIX)',
          desc: 'Mahalliy provayderlar trafigi almashinuv nuqtasi (100G Peering Fabric)',
        },
      },
      r_sarkor: {
        id: 103,
        type: 'router',
        x: 400,
        y: 140,
        config: {
          hostname: 'SARKOR-BORDER',
          city: 'Tashkent',
          as_number: 'AS28910',
          daemons: ['bgpd'],
          label: 'Sarkor Telecom AS28910',
        },
      },
      r_east: {
        id: 104,
        type: 'router',
        x: 560,
        y: 140,
        config: {
          hostname: 'EAST-BORDER',
          city: 'Tashkent',
          as_number: 'AS44140',
          daemons: ['bgpd'],
          label: 'East Telecom',
        },
      },
      r_sam: {
        id: 105,
        type: 'router',
        x: 360,
        y: 290,
        config: {
          hostname: 'SAM-REG-01',
          city: 'Samarkand',
          as_number: 'AS28513',
          daemons: ['ospfd', 'bgpd'],
          label: 'Samarqand Magistrali',
        },
      },
      r_bukh: {
        id: 106,
        type: 'router',
        x: 250,
        y: 340,
        config: {
          hostname: 'BUKH-REG-01',
          city: 'Bukhara',
          as_number: 'AS28513',
          daemons: ['ospfd', 'bgpd'],
          label: 'Buxoro Magistrali',
        },
      },
      r_ferg: {
        id: 107,
        type: 'router',
        x: 610,
        y: 260,
        config: {
          hostname: 'FERG-REG-01',
          city: 'Fergana',
          as_number: 'AS28513',
          daemons: ['ospfd', 'bgpd'],
          label: "Farg'ona Vodiysi",
        },
      },
      r_almaty: {
        id: 108,
        type: 'router',
        x: 650,
        y: 110,
        config: {
          hostname: 'KZ-ALMATY-UPSTREAM',
          city: 'Almaty',
          as_number: 'AS9198',
          daemons: ['bgpd'],
          label: 'Kazakhtelecom AS9198',
          desc: "Qozog'iston orqali xalqaro shimoliy tranzit",
        },
      },
      r_fra: {
        id: 109,
        type: 'router',
        x: 140,
        y: 110,
        config: {
          hostname: 'DECIX-FRA-GW',
          city: 'Frankfurt',
          as_number: 'AS6695',
          daemons: ['bgpd'],
          label: 'DE-CIX Frankfurt (Tier-1)',
          desc: "Yevropa asosiy Internet trafigi darvozasi",
        },
      },
      srv_dns: {
        id: 110,
        type: 'server',
        x: 480,
        y: 70,
        config: {
          hostname: 'ANYCAST-DNS-UZ',
          city: 'Tashkent',
          ip: '1.1.1.1/24',
          label: 'Anycast DNS 1.1.1.1 (Tashkent Edge)',
          role: 'dns',
        },
      },
      pc_user: {
        id: 111,
        type: 'host',
        x: 480,
        y: 310,
        config: {
          hostname: 'user-tashkent',
          city: 'Tashkent',
          ip: '192.168.1.10/24',
          label: 'Foydalanuvchi (Toshkent)',
        },
      },
    },
    links: {
      l_uztel_uzix: {
        a: { dev: 'r_uztel', port: 1 },
        b: { dev: 'sw_uzix', port: 1 },
        params: { bw: 100000, delay: '0.2ms', jitter: '0.05ms', loss: 0, queue: 1000 },
        up: true,
      },
      l_sarkor_uzix: {
        a: { dev: 'r_sarkor', port: 1 },
        b: { dev: 'sw_uzix', port: 2 },
        params: { bw: 40000, delay: '0.2ms', jitter: '0.05ms', loss: 0, queue: 500 },
        up: true,
      },
      l_east_uzix: {
        a: { dev: 'r_east', port: 1 },
        b: { dev: 'sw_uzix', port: 3 },
        params: { bw: 40000, delay: '0.2ms', jitter: '0.05ms', loss: 0, queue: 500 },
        up: true,
      },
      l_uzix_dns: {
        a: { dev: 'sw_uzix', port: 4 },
        b: { dev: 'srv_dns', port: 1 },
        params: { bw: 10000, delay: '0.1ms', jitter: '0.02ms', loss: 0, queue: 200 },
        up: true,
      },
      l_uztel_sam: {
        a: { dev: 'r_uztel', port: 2 },
        b: { dev: 'r_sam', port: 1 },
        params: { bw: 40000, delay: '3.8ms', jitter: '0.1ms', loss: 0, queue: 500 },
        up: true,
      },
      l_sam_bukh: {
        a: { dev: 'r_sam', port: 2 },
        b: { dev: 'r_bukh', port: 1 },
        params: { bw: 40000, delay: '3.2ms', jitter: '0.1ms', loss: 0, queue: 500 },
        up: true,
      },
      l_uztel_ferg: {
        a: { dev: 'r_uztel', port: 3 },
        b: { dev: 'r_ferg', port: 1 },
        params: { bw: 40000, delay: '4.0ms', jitter: '0.1ms', loss: 0, queue: 500 },
        up: true,
      },
      l_uztel_almaty: {
        a: { dev: 'r_uztel', port: 4 },
        b: { dev: 'r_almaty', port: 1 },
        params: { bw: 100000, delay: '11.5ms', jitter: '0.2ms', loss: 0, queue: 1000 },
        up: true,
      },
      l_uztel_fra: {
        a: { dev: 'r_uztel', port: 5 },
        b: { dev: 'r_fra', port: 1 },
        params: { bw: 100000, delay: '46.8ms', jitter: '0.5ms', loss: 0, queue: 2000 },
        up: true,
      },
      l_uztel_user: {
        a: { dev: 'r_uztel', port: 6 },
        b: { dev: 'pc_user', port: 1 },
        params: { bw: 1000, delay: '1.0ms', jitter: '0.1ms', loss: 0, queue: 100 },
        up: true,
      },
    },
    p4_programs: {},
    controllers: {},
    scenarios: {},
  }
}

/**
 * 2. Global Qit'alararo Tier-1 (DE-CIX, Atlantika/Tinch okeani tolalari, Anycast)
 */
export function getGlobalTier1Blueprint(): Project {
  return {
    version: 1,
    name: "global_tier1_transcontinental",
    notes: "Global Qit'alararo Tier-1 Magistrali: Transatlantik TAT-14, Transpacific FASTER, DE-CIX Frankfurt, AMS-IX, Equinix Ashburn va Anycast DNS.",
    meters_per_px: 2000,
    devices: {
      r_uzb: {
        id: 201,
        type: 'router',
        x: 520,
        y: 200,
        config: {
          hostname: 'UZB-GATEWAY',
          city: 'Tashkent',
          as_number: 'AS28513',
          label: 'UZTELECOM AS28513',
          daemons: ['bgpd'],
        },
      },
      r_fra: {
        id: 202,
        type: 'router',
        x: 360,
        y: 160,
        config: {
          hostname: 'DECIX-FRA',
          city: 'Frankfurt',
          as_number: 'AS6695',
          label: 'DE-CIX Frankfurt AS6695',
          daemons: ['bgpd'],
        },
      },
      r_ams: {
        id: 203,
        type: 'router',
        x: 320,
        y: 130,
        config: {
          hostname: 'AMSIX-ARELION',
          city: 'Amsterdam',
          as_number: 'AS1299',
          label: 'AMS-IX / Arelion AS1299',
          daemons: ['bgpd'],
        },
      },
      r_lon: {
        id: 204,
        type: 'router',
        x: 270,
        y: 140,
        config: {
          hostname: 'LINX-LONDON',
          city: 'London',
          as_number: 'AS5459',
          label: 'LINX London Tier-1',
          daemons: ['bgpd'],
        },
      },
      r_nyc: {
        id: 205,
        type: 'router',
        x: 160,
        y: 190,
        config: {
          hostname: 'LUMEN-NYC-CORE',
          city: 'New York',
          as_number: 'AS3356',
          label: 'Lumen (Level 3) AS3356',
          daemons: ['bgpd'],
        },
      },
      r_ash: {
        id: 206,
        type: 'router',
        x: 180,
        y: 240,
        config: {
          hostname: 'EQUINIX-ASHBURN',
          city: 'Ashburn',
          as_number: 'AS13335',
          label: 'Equinix Ashburn (Data Center Capital)',
          daemons: ['bgpd'],
        },
      },
      r_tyo: {
        id: 207,
        type: 'router',
        x: 760,
        y: 190,
        config: {
          hostname: 'NTT-TOKYO-CORE',
          city: 'Tokyo',
          as_number: 'AS2914',
          label: 'NTT Communications AS2914',
          daemons: ['bgpd'],
        },
      },
      r_sin: {
        id: 208,
        type: 'router',
        x: 680,
        y: 310,
        config: {
          hostname: 'SINGTEL-SGIX',
          city: 'Singapore',
          as_number: 'AS4657',
          label: 'Singtel / SGIX Singapore',
          daemons: ['bgpd'],
        },
      },
      srv_dns_tash: {
        id: 209,
        type: 'server',
        x: 520,
        y: 140,
        config: {
          hostname: 'ANYCAST-TASHKENT',
          city: 'Tashkent',
          ip: '1.1.1.1/24',
          label: 'Anycast 1.1.1.1 (Tashkent 2ms)',
          role: 'dns',
        },
      },
      srv_dns_fra: {
        id: 210,
        type: 'server',
        x: 360,
        y: 90,
        config: {
          hostname: 'ANYCAST-FRANKFURT',
          city: 'Frankfurt',
          ip: '1.1.1.1/24',
          label: 'Anycast 1.1.1.1 (Frankfurt 48ms)',
          role: 'dns',
        },
      },
      pc_client: {
        id: 211,
        type: 'host',
        x: 520,
        y: 270,
        config: {
          hostname: 'client-tashkent',
          city: 'Tashkent',
          ip: '192.168.100.5/24',
          label: 'Internet Foydalanuvchi',
        },
      },
    },
    links: {
      l_uzb_fra: {
        a: { dev: 'r_uzb', port: 1 },
        b: { dev: 'r_fra', port: 1 },
        params: { bw: 100000, delay: '46.8ms', jitter: '0.4ms', loss: 0, queue: 2000 },
        up: true,
      },
      l_fra_ams: {
        a: { dev: 'r_fra', port: 2 },
        b: { dev: 'r_ams', port: 1 },
        params: { bw: 400000, delay: '3.5ms', jitter: '0.05ms', loss: 0, queue: 4000 },
        up: true,
      },
      l_ams_lon: {
        a: { dev: 'r_ams', port: 2 },
        b: { dev: 'r_lon', port: 1 },
        params: { bw: 400000, delay: '4.8ms', jitter: '0.05ms', loss: 0, queue: 4000 },
        up: true,
      },
      // Transatlantik TAT-14 / Dunant
      l_tat14: {
        a: { dev: 'r_lon', port: 2 },
        b: { dev: 'r_nyc', port: 1 },
        params: { bw: 100000, delay: '64.8ms', jitter: '0.6ms', loss: 0, queue: 2000 },
        up: true,
      },
      l_nyc_ash: {
        a: { dev: 'r_nyc', port: 2 },
        b: { dev: 'r_ash', port: 1 },
        params: { bw: 400000, delay: '5.2ms', jitter: '0.08ms', loss: 0, queue: 4000 },
        up: true,
      },
      // Transpacific FASTER
      l_faster: {
        a: { dev: 'r_ash', port: 2 },
        b: { dev: 'r_tyo', port: 1 },
        params: { bw: 100000, delay: '104.5ms', jitter: '1.0ms', loss: 0, queue: 2000 },
        up: true,
      },
      // Osiyo bog'lanishi (Tokyo - Singapore)
      l_tyo_sin: {
        a: { dev: 'r_tyo', port: 2 },
        b: { dev: 'r_sin', port: 1 },
        params: { bw: 100000, delay: '62.4ms', jitter: '0.5ms', loss: 0, queue: 2000 },
        up: true,
      },
      // SEA-ME-WE 5 (Singapore - Frankfurt)
      l_smw5: {
        a: { dev: 'r_sin', port: 2 },
        b: { dev: 'r_fra', port: 3 },
        params: { bw: 100000, delay: '119.5ms', jitter: '1.2ms', loss: 0, queue: 2000 },
        up: true,
      },
      l_uzb_dns: {
        a: { dev: 'r_uzb', port: 2 },
        b: { dev: 'srv_dns_tash', port: 1 },
        params: { bw: 10000, delay: '0.5ms', jitter: '0.02ms', loss: 0, queue: 200 },
        up: true,
      },
      l_fra_dns: {
        a: { dev: 'r_fra', port: 4 },
        b: { dev: 'srv_dns_fra', port: 1 },
        params: { bw: 10000, delay: '0.5ms', jitter: '0.02ms', loss: 0, queue: 200 },
        up: true,
      },
      l_uzb_client: {
        a: { dev: 'r_uzb', port: 3 },
        b: { dev: 'pc_client', port: 1 },
        params: { bw: 1000, delay: '1.0ms', jitter: '0.1ms', loss: 0, queue: 100 },
        up: true,
      },
    },
    p4_programs: {},
    controllers: {},
    scenarios: {},
  }
}

/**
 * 3. Toshkent Shahar GPON / FTTH Tarmog'i
 */
export function getCityFtthGponBlueprint(): Project {
  return {
    version: 1,
    name: "tashkent_metro_gpon_ftth",
    notes: "Toshkent Shahar GPON / FTTH Tarmog'i: Metro Core (100G) ➔ BNG (Broadband Gateway) ➔ OLT (Optical Line Terminal) ➔ Optik Splitterlar ➔ ONT Wi-Fi & 5G gNodeB.",
    meters_per_px: 50,
    devices: {
      r_metro_core: {
        id: 301,
        type: 'router',
        x: 480,
        y: 80,
        config: {
          hostname: 'METRO-CORE-100G',
          city: 'Tashkent Metro',
          label: 'Metro Core 100G IP/MPLS',
          daemons: ['ospfd'],
        },
      },
      r_bng: {
        id: 302,
        type: 'router',
        x: 480,
        y: 160,
        config: {
          hostname: 'BNG-GATEWAY-01',
          city: 'Tashkent BNG',
          label: 'BNG (PPPoE / IPoE / CGNAT)',
          daemons: ['ospfd'],
          desc: "Abonentlar autentifikatsiyasi va tezlikni cheklovchi BNG shlyuzi",
        },
      },
      sw_olt: {
        id: 303,
        type: 'switch',
        x: 480,
        y: 240,
        config: {
          hostname: 'HUAWEI-OLT-XGSPON',
          city: 'Tashkent OLT',
          label: 'OLT 10G XGS-PON Terminal',
          desc: "16x PON portli optik liniya terminali",
        },
      },
      sw_split1: {
        id: 304,
        type: 'switch',
        x: 340,
        y: 330,
        config: {
          hostname: 'SPLITTER-1-16-YUNUSABAD',
          city: 'Yunusabad',
          label: '1:16 Passiv Optik Splitter (Yunusobod)',
          desc: "Ko'p qavatli uy pod'ezdidagi passiv tola taqsimlagich",
        },
      },
      sw_split2: {
        id: 305,
        type: 'switch',
        x: 620,
        y: 330,
        config: {
          hostname: 'SPLITTER-1-32-MIRZOULUGBEK',
          city: 'Mirzo Ulugbek',
          label: '1:32 Passiv Optik Splitter (Mirzo Ulug\'bek)',
          desc: 'Kvartiralar klasteri optik taqsimlagichi',
        },
      },
      ont_res1: {
        id: 306,
        type: 'workstation',
        x: 270,
        y: 430,
        config: {
          hostname: 'ont-abonent-1',
          label: 'Xonadon #42 (ONT Wi-Fi 6 100Mbps)',
          ip: '10.50.1.42/24',
        },
      },
      ont_res2: {
        id: 307,
        type: 'laptop',
        x: 400,
        y: 430,
        config: {
          hostname: 'ont-abonent-2',
          label: 'Xonadon #78 (ONT 300Mbps Smart TV)',
          ip: '10.50.1.78/24',
        },
      },
      ont_corp: {
        id: 308,
        type: 'server',
        x: 550,
        y: 430,
        config: {
          hostname: 'business-ftth-server',
          label: 'Korporativ Biznes (Dedicated 1Gbps)',
          ip: '10.50.2.10/24',
          role: 'web',
        },
      },
      gnodeb_5g: {
        id: 309,
        type: 'wifiap',
        x: 690,
        y: 430,
        config: {
          hostname: '5G-GNODEB-MACRO',
          label: '5G gNodeB Cellular Macro Site',
          desc: 'Mobil operator 5G baza stansiyasi (Fronthaul / Midhaul)',
        },
      },
    },
    links: {
      l_core_bng: {
        a: { dev: 'r_metro_core', port: 1 },
        b: { dev: 'r_bng', port: 1 },
        params: { bw: 100000, delay: '0.3ms', jitter: '0.02ms', loss: 0, queue: 1000 },
        up: true,
      },
      l_bng_olt: {
        a: { dev: 'r_bng', port: 2 },
        b: { dev: 'sw_olt', port: 1 },
        params: { bw: 40000, delay: '0.4ms', jitter: '0.03ms', loss: 0, queue: 800 },
        up: true,
      },
      l_olt_split1: {
        a: { dev: 'sw_olt', port: 2 },
        b: { dev: 'sw_split1', port: 1 },
        params: { bw: 10000, delay: '0.8ms', jitter: '0.05ms', loss: 0, queue: 500 },
        up: true,
      },
      l_olt_split2: {
        a: { dev: 'sw_olt', port: 3 },
        b: { dev: 'sw_split2', port: 1 },
        params: { bw: 10000, delay: '0.9ms', jitter: '0.05ms', loss: 0, queue: 500 },
        up: true,
      },
      l_split1_res1: {
        a: { dev: 'sw_split1', port: 2 },
        b: { dev: 'ont_res1', port: 1 },
        params: { bw: 100, delay: '0.2ms', jitter: '0.05ms', loss: 0, queue: 100 },
        up: true,
      },
      l_split1_res2: {
        a: { dev: 'sw_split1', port: 3 },
        b: { dev: 'ont_res2', port: 1 },
        params: { bw: 300, delay: '0.2ms', jitter: '0.05ms', loss: 0, queue: 150 },
        up: true,
      },
      l_split2_corp: {
        a: { dev: 'sw_split2', port: 2 },
        b: { dev: 'ont_corp', port: 1 },
        params: { bw: 1000, delay: '0.2ms', jitter: '0.05ms', loss: 0, queue: 300 },
        up: true,
      },
      l_split2_5g: {
        a: { dev: 'sw_split2', port: 3 },
        b: { dev: 'gnodeb_5g', port: 1 },
        params: { bw: 10000, delay: '0.4ms', jitter: '0.02ms', loss: 0, queue: 1000 },
        up: true,
      },
    },
    p4_programs: {},
    controllers: {},
    scenarios: {},
  }
}

export const GEO_BLUEPRINTS: Record<string, { title: string; desc: string; icon: string; get: () => Project }> = {
  uzbekistan_backbone: {
    title: "🇺🇿 O'zbekiston Milliy Magistrali (UzIX + UZTELECOM)",
    desc: "UZTELECOM AS28513, Tashkent-IX 100G Peering LAN, viloyat magistrallari va xalqaro chiqish",
    icon: '🇺🇿',
    get: getUzbekistanBackboneBlueprint,
  },
  global_transcontinental: {
    title: "🌍 Global Qit'alararo Tier-1 (DE-CIX, Atlantika/Tinch okeani tolalari, Anycast)",
    desc: "Transatlantika TAT-14, Transpacific FASTER, DE-CIX Frankfurt, AMS-IX va Anycast 1.1.1.1",
    icon: '🌍',
    get: getGlobalTier1Blueprint,
  },
  city_ftth_gpon: {
    title: "🏙️ Toshkent Shahar GPON / FTTH Tarmog'i",
    desc: "100G Metro Core ➔ BNG ➔ 10G OLT ➔ 1:32 Splitterlar ➔ Kvartiralar ONT & 5G baza stansiyasi",
    icon: '🏙️',
    get: getCityFtthGponBlueprint,
  },
}
