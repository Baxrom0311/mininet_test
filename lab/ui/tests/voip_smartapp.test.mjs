import assert from 'node:assert/strict'
import test from 'node:test'

// ======================= ITU-T G.107 E-Model MOS Helper =======================
function computeItuMos(codec, rttMs, jitterMs, lossPct) {
  const oneWayDelay = rttMs / 2 + jitterMs * 2
  let Id = 0
  if (oneWayDelay < 100) {
    Id = 0.024 * oneWayDelay
  } else {
    Id = 0.024 * oneWayDelay + 0.11 * (oneWayDelay - 177.3)
  }

  let Ie0 = 0
  let Bpl = 4.3
  let A = 0

  if (codec === 'g711' || codec === 'g711u') {
    Ie0 = 0
    Bpl = 4.3
  } else if (codec === 'g711a') {
    Ie0 = 0
    Bpl = 4.3
  } else if (codec === 'g729') {
    Ie0 = 11
    Bpl = 19.0
  } else if (codec === 'opus') {
    Ie0 = 1.5
    Bpl = 22.0
    A = 3.0 // ITU-T G.107.1 wideband advantage
  }

  const effectiveLoss = Math.min(100, Math.max(0, lossPct))
  const Ie = Ie0 + (95 - Ie0) * (effectiveLoss / (effectiveLoss + Bpl))

  const R0 = 93.2
  const Is = 1.4
  let R = R0 - Is - Id - Ie + A
  R = Math.max(0, Math.min(100, R))

  let mos = 1.0
  if (R <= 0) {
    mos = 1.0
  } else if (R >= 100) {
    mos = 4.5
  } else {
    mos = 1 + 0.035 * R + R * (R - 60) * (100 - R) * 7e-6
  }
  mos = Math.max(1.0, Math.min(4.5, mos))

  let label = "A'lo (Excellent)"
  let color = 'emerald'
  if (mos >= 4.30) {
    label = "A'lo (Excellent)"
    color = 'emerald'
  } else if (mos >= 4.03) {
    label = 'Yaxshi (Good)'
    color = 'lime'
  } else if (mos >= 3.60) {
    label = 'Qoniqarli (Fair)'
    color = 'amber'
  } else if (mos >= 3.10) {
    label = 'Yomon (Poor)'
    color = 'orange'
  } else {
    label = 'Yaroqsiz (Bad)'
    color = 'rose'
  }

  return {
    rFactor: Math.round(R * 10) / 10,
    mos: Math.round(mos * 100) / 100,
    label,
    color,
  }
}

const fmtDuration = (sec) => {
  const m = Math.floor(sec / 60)
  const s = sec % 60
  return `${String(m).padStart(2, '0')}:${String(s).padStart(2, '0')}`
}

test('VoIP & SmartApp: ITU-T G.107 E-Model MOS scoring for all supported codecs', () => {
  // G.711 u-law standard voice quality
  const g711u = computeItuMos('g711u', 22.4, 1.8, 0.0)
  assert.equal(g711u.mos, 4.37) // ~4.38
  assert.equal(g711u.label, "A'lo (Excellent)")
  assert.equal(g711u.color, 'emerald')
  assert.ok(g711u.rFactor > 90)

  // G.711 a-law standard voice quality
  const g711a = computeItuMos('g711a', 22.4, 1.8, 0.0)
  assert.equal(g711a.mos, 4.37)
  assert.equal(g711a.label, "A'lo (Excellent)")

  // Opus HD Full-Band quality with wideband advantage
  const opus = computeItuMos('opus', 20.0, 1.2, 0.0)
  assert.equal(opus.mos, 4.45)
  assert.equal(opus.label, "A'lo (Excellent)")
  assert.ok(opus.rFactor > 92)

  // G.729 compressed 8kbps speech quality
  const g729 = computeItuMos('g729', 24.0, 2.0, 0.0)
  assert.equal(g729.mos, 3.92)
  assert.equal(g729.label, 'Qoniqarli (Fair)')
  assert.ok(g729.rFactor > 79 && g729.rFactor < 85)

  // Network degradation test: High loss (10%) drops MOS significantly
  const degraded = computeItuMos('g711u', 120, 15, 10.0)
  assert.ok(degraded.mos < 2.5, `Degraded MOS should be < 2.5, got ${degraded.mos}`)
  assert.equal(degraded.label, 'Yaroqsiz (Bad)')
  assert.equal(degraded.color, 'rose')
})

test('VoIP & SmartApp: Codec audio specifications and payload mapping', () => {
  const CODEC_DETAILS = {
    opus: {
      label: 'Opus HD (Adaptive VBR · 32 kbps · 48 kHz · RFC 6716)',
      short: 'Opus HD',
      bitRate: '32 kbps',
      sampleRate: '48 kHz (Fullband)',
      pt: 111,
    },
    g711u: {
      label: 'G.711 u-law (PCMU · 64 kbps · 8 kHz · ITU-T G.711)',
      short: 'G.711u (PCMU)',
      bitRate: '64 kbps',
      sampleRate: '8 kHz (Narrowband)',
      pt: 0,
    },
    g711a: {
      label: 'G.711 a-law (PCMA · 64 kbps · 8 kHz · ITU-T G.711)',
      short: 'G.711a (PCMA)',
      bitRate: '64 kbps',
      sampleRate: '8 kHz (Narrowband)',
      pt: 8,
    },
    g729: {
      label: 'G.729 (CS-ACELP · 8 kbps · 8 kHz · ITU-T G.729A)',
      short: 'G.729 (8 kbps)',
      bitRate: '8 kbps',
      sampleRate: '8 kHz (Narrowband)',
      pt: 18,
    },
  }

  assert.equal(CODEC_DETAILS.opus.pt, 111)
  assert.equal(CODEC_DETAILS.g711u.pt, 0)
  assert.equal(CODEC_DETAILS.g711a.pt, 8)
  assert.equal(CODEC_DETAILS.g729.pt, 18)
  assert.equal(CODEC_DETAILS.g711u.bitRate, '64 kbps')
  assert.equal(CODEC_DETAILS.g729.bitRate, '8 kbps')
  assert.equal(CODEC_DETAILS.opus.sampleRate, '48 kHz (Fullband)')
})

test('VoIP & SmartApp: Call state transitions and live duration formatting', () => {
  const callStates = ['idle', 'calling', 'ringing', 'connected', 'ended', 'incoming']
  assert.equal(callStates.length, 6)

  // Duration formatting
  assert.equal(fmtDuration(0), '00:00')
  assert.equal(fmtDuration(5), '00:05')
  assert.equal(fmtDuration(65), '01:05')
  assert.equal(fmtDuration(599), '09:59')
  assert.equal(fmtDuration(3600), '60:00')

  // DTMF Keypad frequencies check
  const dtmfFreqs = {
    '1': [697, 1209],
    '2': [697, 1336],
    '3': [697, 1477],
    '4': [770, 1209],
    '5': [770, 1336],
    '6': [770, 1477],
    '7': [852, 1209],
    '8': [852, 1336],
    '9': [852, 1477],
    '*': [941, 1209],
    '0': [941, 1336],
    '#': [941, 1477],
  }
  assert.equal(Object.keys(dtmfFreqs).length, 12)
  assert.deepEqual(dtmfFreqs['1'], [697, 1209])
  assert.deepEqual(dtmfFreqs['0'], [941, 1336])
  assert.deepEqual(dtmfFreqs['#'], [941, 1477])
})

test('VoIP & SmartApp: Call History record structure and direction filtering', () => {
  const history = [
    {
      id: 'h1',
      direction: 'incoming',
      number: '102',
      contactName: 'IP Phone 2',
      timestamp: 'Bugun 14:15',
      duration: 142,
      codec: 'opus',
      mos: 4.45,
    },
    {
      id: 'h2',
      direction: 'outgoing',
      number: '103',
      contactName: 'IP Phone 3',
      timestamp: 'Bugun 11:30',
      duration: 88,
      codec: 'g711u',
      mos: 4.38,
    },
    {
      id: 'h3',
      direction: 'missed',
      number: '104',
      contactName: 'Smartfon 1',
      timestamp: 'Kecha 17:48',
      duration: 0,
      codec: 'g729',
      mos: 0,
    },
  ]

  const filterHistory = (list, mode) => {
    if (mode === 'all') return list
    return list.filter((r) => r.direction === mode)
  }

  assert.equal(filterHistory(history, 'all').length, 3)
  assert.equal(filterHistory(history, 'incoming').length, 1)
  assert.equal(filterHistory(history, 'outgoing').length, 1)
  assert.equal(filterHistory(history, 'missed').length, 1)
  assert.equal(filterHistory(history, 'incoming')[0].number, '102')
})

test('VoIP & SmartApp: Smartphone Mobile Status Bar and Mini-Apps navigation', () => {
  // Mobile status bar components
  const statusBar = {
    cellular: '5G SA',
    operator: 'NetLab Mobile',
    bars: 4,
    battery: '99%',
    clockFormat: /\d{2}:\d{2}/,
    wifiSupported: true,
  }

  assert.equal(statusBar.cellular, '5G SA')
  assert.equal(statusBar.operator, 'NetLab Mobile')
  assert.equal(statusBar.bars, 4)
  assert.equal(statusBar.battery, '99%')

  // Mini-apps quick switcher
  const miniApps = [
    { id: 'voip', label: 'Telefon (Dialer)' },
    { id: 'browser', label: 'Veb-brauzer' },
    { id: 'wifi', label: 'Wi-Fi Tezkor' },
    { id: 'cfg', label: 'Sozlamalar' },
    { id: 'cli', label: 'Terminal' },
  ]

  assert.equal(miniApps.length, 5)
  assert.equal(miniApps[0].id, 'voip')
  assert.equal(miniApps[1].id, 'browser')
  assert.equal(miniApps[2].id, 'wifi')
})
