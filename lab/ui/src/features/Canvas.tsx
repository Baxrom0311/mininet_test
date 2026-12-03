/** Topologiya kanvasi (SVG): joylash, ko'chirish, kabel ulash, pan/zoom, paket animatsiyasi,
 *  kabel yuklamasi, Wi-Fi qamrovi va radio yorliqlari, ssenariy harakatlari, masshtab. */
import { Suspense, lazy, useCallback, useEffect, useMemo, useRef, useState } from 'react'
import { BoxSelect, ChevronDown, Layers, Maximize2, Minus, Pause, Play, Plus, Radio, SkipForward, Sparkles, Trash2, X } from 'lucide-react'
import { ICON_PATHS, getServerIconHtml } from '@/components/DeviceIcon'
import { Button } from '@/components/ui/button'
import { toast } from '@/components/ui/toast'
import { api, formatApiError } from '@/lib/api'
import { on } from '@/lib/bus'
import { PROTO_COLORS, fmtBps } from '@/lib/format'
import { CanvasZones, type ZoneMode } from './CanvasZones'
import { alignDevices, computeMarqueeRect, distributeDevices, findDevicesInMarquee, type AlignmentType, type MarqueeRect } from '@/lib/marquee'
import { animateLayoutTransition, computeLayout, type LayoutType } from '@/lib/layout'
import { addDevice, addLink, devLabel, moveDevice, moveDevices, openWin, pushHistory, removeDevice, removeDevices, removeLink, select, serverRoleLabel, setMode, useStore } from '@/lib/store'
import type { DeviceType, Project, ServerRole } from '@/lib/types'
import { apConfig, linkEstimate, mpp as mppOf, range, rangeForSnr } from '@/lib/wifi'
import { cn } from '@/lib/utils'

const GeoMapCanvas = lazy(() => import('./GeoMapCanvas').then((m) => ({ default: m.GeoMapCanvas })))

const R = 26

export interface CanvasApi {
  fit: () => void
  setGeoMode?: (geo: boolean) => void
}
export const canvasApi: CanvasApi = { fit: () => {} }
export let hiddenProtos = new Set<string>()
export const setHiddenProtos = (s: Set<string>) => { hiddenProtos = s }

interface ActivePacket {
  el: SVGElement
  x1: number
  y1: number
  x2: number
  y2: number
  angle: number
  t0: number
  p: any
}

export function Canvas() {
  const project = useStore((s) => s.project)
  const selection = useStore((s) => s.selection)
  const mode = useStore((s) => s.mode)
  const placeType = useStore((s) => s.placeType)
  const placeRole = useStore((s) => s.placeRole)
  const linkSrc = useStore((s) => s.linkSrc)
  const pingSrc = useStore((s) => s.pingSrc)
  const stats = useStore((s) => s.stats)
  const running = useStore((s) => s.status.running)
  const overlay = useStore((s) => s.overlay)
  const wifi = useStore((s) => s.info?.wifi)
  const svgRef = useRef<SVGSVGElement>(null)
  const pktRef = useRef<SVGGElement>(null)
  const [view, setView] = useState({ tx: 0, ty: 0, k: 1 })
  const viewRef = useRef(view); viewRef.current = view
  const [ghost, setGhost] = useState<{ x: number; y: number } | null>(null)
  const drag = useRef<{
    name?: string
    dx?: number
    dy?: number
    multi?: { name: string; offsets: Record<string, { dx: number; dy: number }> }
    marquee?: { startWorld: { x: number; y: number } }
    pan?: { x: number; y: number; tx: number; ty: number }
    moved?: boolean
    before?: Project
  } | null>(null)
  const lastClick = useRef({ name: '', t: 0 })
  const [zoneMode, setZoneMode] = useState<ZoneMode>('subnet')
  const [marqueeBox, setMarqueeBox] = useState<MarqueeRect | null>(null)
  const [marqueeHighlighted, setMarqueeHighlighted] = useState<string[]>([])
  const [boxSelectTool, setBoxSelectTool] = useState(false)
  const [layoutMenuOpen, setLayoutMenuOpen] = useState(false)
  const [simPaused, setSimPaused] = useState(false)
  const [simSpeed, setSimSpeed] = useState<number>(1)
  const simPausedRef = useRef(simPaused); simPausedRef.current = simPaused
  const simSpeedRef = useRef(simSpeed); simSpeedRef.current = simSpeed
  const activePktsRef = useRef<ActivePacket[]>([])
  const [canvasViewMode, setCanvasViewMode] = useState<'schematic' | 'geo'>('schematic')

  useEffect(() => {
    canvasApi.setGeoMode = (geo: boolean) => setCanvasViewMode(geo ? 'geo' : 'schematic')
  }, [])

  const selectedDevNames = useMemo(() => {
    if (!selection) return []
    if (selection.kind === 'device') return [selection.id]
    if (selection.kind === 'multi') return selection.ids
    return []
  }, [selection])

  const handleAlign = (type: AlignmentType) => {
    if (selection?.kind !== 'multi' || selection.ids.length <= 1) return
    const before = useStore.getState().project
    const aligned = alignDevices(before.devices, selection.ids, type)
    if (Object.keys(aligned).length > 0) {
      pushHistory(before)
      moveDevices(aligned, true)
      toast(`Qurilmalar tekislandi: ${type}`, 'ok')
    }
  }

  const handleDistribute = (direction: 'horizontal' | 'vertical') => {
    if (selection?.kind !== 'multi' || selection.ids.length <= 2) return
    const before = useStore.getState().project
    const distributed = distributeDevices(before.devices, selection.ids, direction)
    if (Object.keys(distributed).length > 0) {
      pushHistory(before)
      moveDevices(distributed, true)
      toast(`Qurilmalar bir tekis taqsimlandi (${direction === 'horizontal' ? 'gorizontal' : 'vertikal'})`, 'ok')
    }
  }

  const handleAutoLayout = (type: LayoutType) => {
    const before = useStore.getState().project
    if (!Object.keys(before.devices || {}).length) {
      toast("Kanvasda tekislash uchun qurilmalar mavjud emas", 'error')
      return
    }
    pushHistory(before)
    const newCoords = computeLayout(type, before, { direction: 'TB', iterations: 120, radius: 320 })
    const startPositions: Record<string, { x: number; y: number }> = {}
    for (const [name, target] of Object.entries(newCoords)) {
      startPositions[name] = before.devices[name] ? { x: before.devices[name].x, y: before.devices[name].y } : { ...target }
    }
    const titles: Record<LayoutType, string> = {
      hierarchical: "📐 Qatlamli tekislash (Hierarchical)",
      force: "🌐 Kuchli tekislash (Force-Directed)",
      circular: "⭕ Halqa tekislash (Circular)",
    }
    animateLayoutTransition(
      startPositions,
      newCoords,
      (deltas) => moveDevices(deltas, false),
      () => {
        moveDevices(newCoords, true)
        toast(`${titles[type]} muvaffaqiyatli qo'llandi`, 'ok')
      }
    )
    api.post('/api/net/layout/apply', { project: before, coords: newCoords }).catch(() => {})
  }

  // ---- kabel geometriyasi (parallel kabellar ajratiladi) ----
  const geom = useMemo(() => {
    const out: Record<string, { x1: number; y1: number; x2: number; y2: number; nx: number; ny: number; ux: number; uy: number }> = {}
    const cnt: Record<string, number> = {}, idx: Record<string, number> = {}
    for (const l of Object.values(project.links)) { const k = [l.a.dev, l.b.dev].sort().join('|'); cnt[k] = (cnt[k] || 0) + 1 }
    for (const [lid, l] of Object.entries(project.links)) {
      const A = project.devices[l.a.dev], B = project.devices[l.b.dev]
      if (!A || !B) continue
      const k = [l.a.dev, l.b.dev].sort().join('|')
      const i = (idx[k] = (idx[k] || 0) + 1)
      const dx = B.x - A.x, dy = B.y - A.y, len = Math.hypot(dx, dy) || 1
      const nx = -dy / len, ny = dx / len
      const off = (i - (cnt[k] + 1) / 2) * 14 * (l.a.dev < l.b.dev ? 1 : -1)
      out[lid] = { x1: A.x + nx * off, y1: A.y + ny * off, x2: B.x + nx * off, y2: B.y + ny * off, nx, ny, ux: dx / len, uy: dy / len }
    }
    return out
  }, [project.links, project.devices])
  const geomRef = useRef(geom); geomRef.current = geom

  // Qadamma-qadam simulyatsiya oldinga yurishi (Step Forward)
  const stepForward = useCallback(() => {
    if (!simPausedRef.current) return
    const now = performance.now()
    const duration = 520 / (simSpeedRef.current || 1)
    const stepAmount = duration * 0.15

    const active = activePktsRef.current
    for (let i = active.length - 1; i >= 0; i--) {
      const a = active[i]
      a.t0 -= stepAmount
      const t = (now - a.t0) / duration
      if (t >= 1) {
        a.el.remove()
        active.splice(i, 1)
        continue
      }
      const e = t < 0.5 ? 2 * t * t : 1 - Math.pow(-2 * t + 2, 2) / 2
      const cx = a.x1 + (a.x2 - a.x1) * e
      const cy = a.y1 + (a.y2 - a.y1) * e
      a.el.setAttribute('transform', `translate(${cx}, ${cy}) rotate(${a.angle})`)
    }
  }, [])

  // ---- paket animatsiyasi (React'dan tashqarida, rAF) ----
  useEffect(() => {
    const active: ActivePacket[] = []
    activePktsRef.current = active
    let lastNow = performance.now()
    let raf = 0
    const tick = (now: number) => {
      if (!simPausedRef.current) {
        for (let i = active.length - 1; i >= 0; i--) {
          const a = active[i]
          const duration = 520 / (simSpeedRef.current || 1)
          const t = (now - a.t0) / duration
          if (t >= 1) { a.el.remove(); active.splice(i, 1); continue }
          const e = t < 0.5 ? 2 * t * t : 1 - Math.pow(-2 * t + 2, 2) / 2
          const cx = a.x1 + (a.x2 - a.x1) * e
          const cy = a.y1 + (a.y2 - a.y1) * e
          a.el.setAttribute('transform', `translate(${cx}, ${cy}) rotate(${a.angle})`)
        }
      } else {
        const elapsed = now - lastNow
        for (const a of active) a.t0 += elapsed
      }
      lastNow = now
      raf = requestAnimationFrame(tick)
    }
    raf = requestAnimationFrame(tick)

    const off = on('ev:packet', (p: { link: string; dir: string; proto: string; dropped?: boolean; summary?: string }) => {
      if (!useStore.getState().status.running || document.hidden || active.length > 260 || hiddenProtos.has(p.proto)) return
      const g = geomRef.current[p.link]; const layer = pktRef.current
      if (!g || !layer) return
      const fwd = p.dir !== 'ba'
      const x1 = fwd ? g.x1 : g.x2, y1 = fwd ? g.y1 : g.y2
      const x2 = fwd ? g.x2 : g.x1, y2 = fwd ? g.y2 : g.y1
      const angle = Math.atan2(y2 - y1, x2 - x1) * (180 / Math.PI)
      const col = p.dropped ? '#ef4444' : (PROTO_COLORS[p.proto] || PROTO_COLORS.other)

      if (p.dropped) {
        // Paket yo'qotilishi (Packet Drop Badge) animatsiyasi
        const mx = (x1 + x2) / 2, my = (y1 + y2) / 2
        createDropBadge(layer, mx, my, p)
        return
      }

      // Cisco Packet Tracer uslubidagi paket konverti (Envelope)
      const gEl = document.createElementNS('http://www.w3.org/2000/svg', 'g')
      gEl.setAttribute('class', 'packet-envelope')
      gEl.setAttribute('style', 'cursor: pointer; pointer-events: auto;')

      // Konvert asosiy tanasi
      const rect = document.createElementNS('http://www.w3.org/2000/svg', 'rect')
      rect.setAttribute('x', '-12')
      rect.setAttribute('y', '-8')
      rect.setAttribute('width', '24')
      rect.setAttribute('height', '16')
      rect.setAttribute('rx', '2.5')
      rect.setAttribute('fill', col)
      rect.setAttribute('stroke', '#ffffff')
      rect.setAttribute('stroke-width', '0.9')
      rect.setAttribute('stroke-opacity', '0.75')
      rect.setAttribute('style', `filter: drop-shadow(0 2px 5px ${col});`)
      gEl.appendChild(rect)

      // Konvert ustki qopqog'i (Flap chizig'i)
      const flap = document.createElementNS('http://www.w3.org/2000/svg', 'path')
      flap.setAttribute('d', 'M-11,-7 L0,1 L11,-7')
      flap.setAttribute('fill', 'none')
      flap.setAttribute('stroke', '#ffffff')
      flap.setAttribute('stroke-width', '1')
      flap.setAttribute('stroke-opacity', '0.85')
      gEl.appendChild(flap)

      // Pastki burchak chiziqlari
      const fold = document.createElementNS('http://www.w3.org/2000/svg', 'path')
      fold.setAttribute('d', 'M-11,7 L-3,1 M11,7 L3,1')
      fold.setAttribute('fill', 'none')
      fold.setAttribute('stroke', '#ffffff')
      fold.setAttribute('stroke-width', '0.75')
      fold.setAttribute('stroke-opacity', '0.4')
      gEl.appendChild(fold)

      // Protokol yorlig'i
      const txt = document.createElementNS('http://www.w3.org/2000/svg', 'text')
      txt.setAttribute('x', '0')
      txt.setAttribute('y', '5')
      txt.setAttribute('text-anchor', 'middle')
      txt.setAttribute('fill', '#ffffff')
      txt.setAttribute('font-size', '6.5')
      txt.setAttribute('font-weight', 'bold')
      txt.setAttribute('font-family', 'monospace')
      txt.setAttribute('style', 'pointer-events: none; user-select: none;')
      txt.textContent = (p.proto || 'PKT').slice(0, 4)
      gEl.appendChild(txt)

      const titleEl = document.createElementNS('http://www.w3.org/2000/svg', 'title')
      titleEl.textContent = `${p.proto}: ${p.summary || `${p.proto} Packet`} (PDU Inspektori uchun bosing)`
      gEl.appendChild(titleEl)

      gEl.onclick = (e) => {
        e.stopPropagation()
        openWin('pdu', `pkt-${Date.now()}`, { arg: p, w: 820, h: 580 })
      }

      gEl.setAttribute('transform', `translate(${x1}, ${y1}) rotate(${angle})`)
      layer.appendChild(gEl)
      active.push({ el: gEl, x1, y1, x2, y2, angle, t0: performance.now(), p })
    })

    return () => { cancelAnimationFrame(raf); off() }
  }, [])

  const toWorld = useCallback((cx: number, cy: number) => {
    const r = svgRef.current!.getBoundingClientRect(), v = viewRef.current
    return { x: (cx - r.left - v.tx) / v.k, y: (cy - r.top - v.ty) / v.k }
  }, [])
  const zoomAt = (f: number, cx?: number, cy?: number) => {
    const r = svgRef.current!.getBoundingClientRect()
    const x = cx ?? r.width / 2, y = cy ?? r.height / 2
    setView((v) => { const k = Math.min(3, Math.max(0.25, v.k * f)); return { k, tx: x - (x - v.tx) * (k / v.k), ty: y - (y - v.ty) * (k / v.k) } })
  }
  const fit = useCallback(() => {
    const ds = Object.values(useStore.getState().project.devices), r = svgRef.current?.getBoundingClientRect()
    if (!ds.length || !r?.width) { setView({ tx: 0, ty: 0, k: 1 }); return }
    const xs = ds.map((d) => d.x), ys = ds.map((d) => d.y)
    const minx = Math.min(...xs) - 90, maxx = Math.max(...xs) + 90, miny = Math.min(...ys) - 90, maxy = Math.max(...ys) + 90
    const k = Math.min(1.6, Math.max(0.3, Math.min(r.width / (maxx - minx), r.height / (maxy - miny))))
    setView({ k, tx: (r.width - (maxx - minx) * k) / 2 - minx * k, ty: (r.height - (maxy - miny) * k) / 2 - miny * k })
  }, [])
  canvasApi.fit = fit
  useEffect(() => { const t = setTimeout(fit, 60); return () => clearTimeout(t) }, [project.name, fit])
  useEffect(() => {
    const el = svgRef.current!
    const onWheel = (ev: WheelEvent) => { ev.preventDefault(); const r = el.getBoundingClientRect(); zoomAt(ev.deltaY < 0 ? 1.1 : 1 / 1.1, ev.clientX - r.left, ev.clientY - r.top) }
    el.addEventListener('wheel', onWheel, { passive: false })
    return () => el.removeEventListener('wheel', onWheel)
  }, [])

  // ---- sichqoncha ----
  const onPointerDown = (ev: React.PointerEvent) => {
    if (ev.button !== 0) return
    const t = ev.target as Element
    const devEl = t.closest('[data-dev]'), linkEl = t.closest('[data-link]')
    const w = toWorld(ev.clientX, ev.clientY)
    const st = useStore.getState()
    if (st.mode === 'pick') { const cb = st.pickCb; setMode('select'); cb?.(w.x, w.y); return }
    if (st.mode === 'place' && !devEl && st.placeType) { addDevice(st.placeType, w.x, w.y, st.placeRole || undefined); if (!ev.shiftKey) setMode('select'); return }
    if (devEl) {
      const name = devEl.getAttribute('data-dev')!
      if (st.mode === 'delete') { removeDevice(name); return }
      if (st.mode === 'link') {
        if (!st.linkSrc) useStore.setState({ linkSrc: name })
        else if (st.linkSrc !== name) { const a = st.linkSrc; useStore.setState({ linkSrc: null }); setGhost(null); addLink(a, name) }
        return
      }
      if (st.mode === 'ping') {
        if (!st.pingSrc) {
          useStore.setState({ pingSrc: name })
          toast(`Ping manbasi: ${name}. Endi qabul qiluvchi qurilmani tanlang.`, 'ok')
        } else if (st.pingSrc === name) {
          useStore.setState({ pingSrc: null })
          toast("Ping sinovi bekor qilindi.", 'ok')
        } else {
          const src = st.pingSrc
          useStore.setState({ pingSrc: null })
          ;(async () => {
            try {
              toast(`Ping jo'natilmoqda: ${src} → ${name}...`, 'ok')
              const res = await api.post<any>('/api/net/ping', { src, dst: name, count: 3 })
              if (res.ok) {
                toast(`✓ Ping muvaffaqiyatli: ${src} → ${name} (RTT: ${res.rtt_avg_ms} ms, 0% loss)`, 'ok')
              } else {
                toast(`✕ Ping yetib bormadi: ${src} → ${name} (${res.summary || formatApiError(res.error, '100% loss')})`, 'error')
              }
            } catch (e: unknown) {
              toast(`Ping xatosi: ${formatApiError(e)}`, 'error')
            }
          })()
        }
        return
      }
      const now = performance.now()
      if (lastClick.current.name === name && now - lastClick.current.t < 380) { lastClick.current = { name: '', t: 0 }; openWin('device', name); return }
      lastClick.current = { name, t: now }

      if (ev.shiftKey) {
        if (st.selection?.kind === 'multi') {
          const next = st.selection.ids.includes(name)
            ? st.selection.ids.filter((id) => id !== name)
            : [...st.selection.ids, name]
          if (next.length === 0) select(null)
          else if (next.length === 1) select({ kind: 'device', id: next[0] })
          else select({ kind: 'multi', ids: next })
        } else if (st.selection?.kind === 'device') {
          if (st.selection.id === name) select(null)
          else select({ kind: 'multi', ids: [st.selection.id, name] })
        } else {
          select({ kind: 'device', id: name })
        }
        return
      }

      if (st.selection?.kind === 'multi' && st.selection.ids.includes(name)) {
        const offsets: Record<string, { dx: number; dy: number }> = {}
        for (const id of st.selection.ids) {
          const cd = st.project.devices[id]
          if (cd) offsets[id] = { dx: w.x - cd.x, dy: w.y - cd.y }
        }
        drag.current = {
          multi: { name, offsets },
          moved: false,
          before: st.project,
        }
        svgRef.current!.setPointerCapture(ev.pointerId)
        return
      }

      select({ kind: 'device', id: name })
      const d = st.project.devices[name]
      drag.current = { name, dx: w.x - d.x, dy: w.y - d.y, moved: false, before: st.project }
      svgRef.current!.setPointerCapture(ev.pointerId)
      return
    }
    if (linkEl) {
      const lid = linkEl.getAttribute('data-link')!
      if (st.mode === 'delete') { removeLink(lid); return }
      select({ kind: 'link', id: lid }); return
    }

    if (ev.shiftKey || boxSelectTool) {
      drag.current = { marquee: { startWorld: w }, moved: false }
      setMarqueeBox({ x: w.x, y: w.y, width: 0, height: 0 })
      setMarqueeHighlighted([])
      svgRef.current!.setPointerCapture(ev.pointerId)
      return
    }

    drag.current = { pan: { x: ev.clientX, y: ev.clientY, tx: viewRef.current.tx, ty: viewRef.current.ty }, moved: false }
    svgRef.current!.setPointerCapture(ev.pointerId)
  }
  const onPointerMove = (ev: React.PointerEvent) => {
    const dr = drag.current
    if (dr?.marquee) {
      const w = toWorld(ev.clientX, ev.clientY)
      dr.moved = true
      const rect = computeMarqueeRect(dr.marquee.startWorld, w)
      setMarqueeBox(rect)
      const matched = findDevicesInMarquee(useStore.getState().project.devices, rect, { mode: 'intersects', deviceRadius: R })
      setMarqueeHighlighted(matched)
      return
    }
    if (dr?.multi) {
      const w = toWorld(ev.clientX, ev.clientY)
      dr.moved = true
      const deltas: Record<string, { x: number; y: number }> = {}
      for (const [id, off] of Object.entries(dr.multi.offsets)) {
        let nx = w.x - off.dx
        let ny = w.y - off.dy
        if (!ev.altKey) { nx = Math.round(nx / 8) * 8; ny = Math.round(ny / 8) * 8 }
        deltas[id] = { x: nx, y: ny }
      }
      moveDevices(deltas)
      return
    }
    if (dr?.name) {
      const w = toWorld(ev.clientX, ev.clientY)
      let nx = w.x - dr.dx!, ny = w.y - dr.dy!
      if (!ev.altKey) { nx = Math.round(nx / 8) * 8; ny = Math.round(ny / 8) * 8 }
      const d = useStore.getState().project.devices[dr.name]
      if (d && (nx !== d.x || ny !== d.y)) { moveDevice(dr.name, nx, ny); dr.moved = true }
    } else if (dr?.pan) {
      const p = dr.pan
      setView((v) => ({ ...v, tx: p.tx + ev.clientX - p.x, ty: p.ty + ev.clientY - p.y })); dr.moved = true
    } else if (useStore.getState().mode === 'link' && useStore.getState().linkSrc) {
      setGhost(toWorld(ev.clientX, ev.clientY))
    }
  }
  const onPointerUp = () => {
    const dr = drag.current
    if (dr?.marquee) {
      const rect = marqueeBox
      setMarqueeBox(null)
      setMarqueeHighlighted([])
      if (dr.moved && rect && (rect.width > 4 || rect.height > 4)) {
        const matched = findDevicesInMarquee(useStore.getState().project.devices, rect, { mode: 'intersects', deviceRadius: R })
        if (matched.length === 1) {
          select({ kind: 'device', id: matched[0] })
          toast(`1 ta qurilma tanlandi: ${matched[0]}`, 'ok')
        } else if (matched.length > 1) {
          select({ kind: 'multi', ids: matched })
          toast(`${matched.length} ta qurilma tanlandi`, 'ok')
        } else {
          select(null)
        }
      } else if (!dr.moved && useStore.getState().selection) {
        select(null)
      }
      drag.current = null
      return
    }
    if (dr?.multi) {
      if (dr.moved) {
        pushHistory(dr.before!, false)
        moveDevices({}, true)
      }
      drag.current = null
      return
    }
    if (dr?.name && dr.moved) { const d = useStore.getState().project.devices[dr.name]; pushHistory(dr.before!, false); moveDevice(dr.name, d.x, d.y, true) }
    if (dr?.pan && !dr.moved && useStore.getState().selection) select(null)
    drag.current = null
  }

  // ---- render ----
  const hint = mode === 'link' ? (linkSrc ? `Kabel: ${linkSrc} → ikkinchi qurilmani bosing` : 'Kabel: birinchi qurilmani bosing (Esc — bekor)')
    : mode === 'ping' ? (pingSrc ? `Ping: ${pingSrc} → qabul qiluvchi qurilmani bosing (Esc — bekor)` : "Ping (Simple PDU): jo'natuvchi qurilmani bosing (Esc — bekor)")
    : mode === 'delete' ? "O'chirish: qurilma yoki kabelni bosing" : mode === 'place' && placeType ? (placeType === 'server' && placeRole ? `Joylash: ${serverRoleLabel(placeRole)} — kanvasga bosing (Shift — bir nechta)` : `Joylash: ${devLabel(placeType)} — kanvasga bosing (Shift — bir nechta)`)
      : mode === 'pick' ? 'Harakat manzili: kanvasdagi nuqtani bosing (Esc — bekor)' : ''
  const m = mppOf(project)
  const scale = (() => {
    const target = (120 / view.k) * m, p = Math.pow(10, Math.floor(Math.log10(target)))
    const nice = [1, 2, 5, 10].map((x) => x * p).filter((x) => x <= target).pop() || p
    return { px: (nice / m) * view.k, label: nice >= 1000 ? nice / 1000 + ' km' : nice + ' m' }
  })()
  const prevPos: Record<string, [number, number]> = {}

  if (canvasViewMode === 'geo') {
    return (
      <div className="relative h-full w-full overflow-hidden">
        {/* Kanvas ko'rinishini almashtirish: Sxematik doska / Geografik Xarita */}
        <div className="absolute top-3 left-3 z-30 flex items-center gap-1 rounded-lg border bg-card/90 p-0.5 shadow-md backdrop-blur select-none">
          <button
            type="button"
            onClick={() => setCanvasViewMode('geo')}
            className="flex items-center gap-1.5 rounded-md px-2.5 py-1 text-xs font-semibold bg-cyan-600 text-white shadow-sm transition-all"
            title="Geografik xarita, suvosti tolalari va BGP Anycast monitoringi"
          >
            <span>🗺️ Geografik Xarita (Geo-Map)</span>
          </button>
          <button
            type="button"
            onClick={() => setCanvasViewMode('schematic')}
            className="flex items-center gap-1.5 rounded-md px-2.5 py-1 text-xs font-medium text-muted-foreground hover:text-foreground transition-all"
            title="Sxematik tarmoq topologiyasi doskasi"
          >
            <span>📐 Sxematik doska (Schematic)</span>
          </button>
        </div>

        <Suspense fallback={<div className="grid h-full w-full place-items-center text-xs text-muted-foreground">Geografik xarita yuklanmoqda…</div>}>
          <GeoMapCanvas onSwitchToSchematic={() => setCanvasViewMode('schematic')} />
        </Suspense>
      </div>
    )
  }

  return (
    <div className={cn('relative h-full w-full overflow-hidden', (mode === 'link' || mode === 'place' || mode === 'pick' || mode === 'ping') && 'cursor-crosshair', mode === 'delete' && 'cursor-not-allowed')}>
      {/* Kanvas ko'rinishini almashtirish: Sxematik doska / Geografik Xarita */}
      <div className="absolute top-3 left-3 z-20 flex items-center gap-1 rounded-lg border bg-card/90 p-0.5 shadow-md backdrop-blur select-none">
        <button
          type="button"
          onClick={() => setCanvasViewMode('schematic')}
          className="flex items-center gap-1.5 rounded-md px-2.5 py-1 text-xs font-semibold bg-primary text-primary-foreground shadow-sm transition-all"
          title="Sxematik tarmoq topologiyasi doskasi"
        >
          <span>📐 Sxematik doska (Schematic)</span>
        </button>
        <button
          type="button"
          onClick={() => setCanvasViewMode('geo')}
          className="flex items-center gap-1.5 rounded-md px-2.5 py-1 text-xs font-medium text-muted-foreground hover:text-foreground transition-all"
          title="Geografik xarita, suvosti tolalari va BGP Anycast monitoringi"
        >
          <span>🗺️ Geografik Xarita (Geo-Map)</span>
        </button>
      </div>
      <svg ref={svgRef} className="block h-full w-full touch-none select-none"
        onPointerDown={onPointerDown} onPointerMove={onPointerMove} onPointerUp={onPointerUp} onPointerCancel={onPointerUp}
        onDragOver={(e) => e.preventDefault()}
        onDrop={(e) => { e.preventDefault(); const t = e.dataTransfer.getData('text/netlab-type') as DeviceType; const role = (e.dataTransfer.getData('text/netlab-role') as ServerRole) || undefined; if (t) { const w = toWorld(e.clientX, e.clientY); addDevice(t, w.x, w.y, role); setMode('select') } }}>
        <defs>
          <pattern id="gridp" width="32" height="32" patternUnits="userSpaceOnUse"><circle cx="1" cy="1" r="1.1" fill="hsl(var(--grid))" /></pattern>
          <marker id="mvarrow" viewBox="0 0 10 10" refX="9" refY="5" markerWidth="7" markerHeight="7" orient="auto-start-reverse"><path d="M0,0 L10,5 L0,10 z" fill="hsl(var(--foreground))" /></marker>
        </defs>
        <g transform={`translate(${view.tx},${view.ty}) scale(${view.k})`}>
          <rect x={-20000} y={-20000} width={40000} height={40000} fill="url(#gridp)" />

          {/* Subnet & VLAN Visual Boundaries (Zonalar) */}
          <CanvasZones
            project={project}
            mode={zoneMode}
            selectedDeviceIds={selectedDevNames}
            onSelectZone={(devs) => {
              if (devs.length === 1) {
                select({ kind: 'device', id: devs[0] })
              } else if (devs.length > 1) {
                select({ kind: 'multi', ids: devs })
              }
            }}
          />

          {/* Wi-Fi qamrovi */}
          {wifi && Object.entries(project.devices).filter(([, d]) => d.type === 'wifiap').map(([n, d]) => {
            const c = apConfig(wifi, d)
            const isMultiSel = selection?.kind === 'multi' && selection.ids.includes(n)
            const sel = (selection?.kind === 'device' && selection.id === n) || isMultiSel
            const rMax = range(wifi, c) / m, rHi = rangeForSnr(wifi, c, 25) / m
            return (
              <g key={'cov' + n} className="pointer-events-none">
                <circle cx={d.x} cy={d.y} r={rMax} fill="hsl(var(--foreground) / 0.025)" stroke="hsl(var(--foreground) / 0.22)" strokeDasharray="3 6" />
                <circle cx={d.x} cy={d.y} r={rHi} fill="hsl(var(--foreground) / 0.03)" stroke="hsl(var(--foreground) / 0.14)" />
                {sel && <text x={d.x} y={d.y - rMax - 6} textAnchor="middle" className="fill-muted-foreground font-mono text-[11px]" style={{ paintOrder: 'stroke', stroke: 'hsl(var(--background))', strokeWidth: 3 }}>
                  qamrov ~{Math.round(range(wifi, c))} m · {c.standard.replace('80211', '802.11')} {c.band} GHz · kanal {c.channel}</text>}
              </g>
            )
          })}
          {/* ssenariy harakatlari */}
          {overlay.map((e, i) => {
            const d = e.device ? project.devices[e.device] : null
            if (!d || !isFinite(e.x as number) || !isFinite(e.y as number)) return null
            const [x0, y0] = prevPos[e.device!] || [d.x, d.y]
            prevPos[e.device!] = [e.x!, e.y!]
            return (
              <g key={'mv' + i} className="pointer-events-none">
                <line x1={x0} y1={y0} x2={e.x} y2={e.y} stroke="hsl(var(--foreground))" strokeWidth={1.8} strokeDasharray="6 5" markerEnd="url(#mvarrow)" opacity={0.7} />
                <circle cx={e.x} cy={e.y} r={6} fill="hsl(var(--foreground) / 0.15)" stroke="hsl(var(--foreground))" />
                <text x={(x0 + e.x!) / 2} y={(y0 + e.y!) / 2 - 8} textAnchor="middle" className="fill-foreground font-mono text-[10.5px]" style={{ paintOrder: 'stroke', stroke: 'hsl(var(--background))', strokeWidth: 3 }}>
                  {e.device}: t={e.t}s → {+e.t + (+(e.duration || 0))}s</text>
              </g>
            )
          })}
          {/* kabellar */}
          {Object.entries(project.links).map(([lid, l]) => {
            const g = geom[lid]; if (!g) return null
            const est = wifi ? linkEstimate(wifi, project, lid) : null
            const down = l.up === false || (est && !est.ok)
            const sel = selection?.kind === 'link' && selection.id === lid
            const st = stats[lid]
            const util = running && st && !down ? st.util || 0 : 0
            
            // OPNET Industrial Link Heatmap Gradient
            let stroke = sel ? 'hsl(var(--foreground))' : 'hsl(var(--muted-foreground) / 0.65)'
            let sw = sel ? 3.5 : 2.2
            let pulseHeat = false

            if (down) {
              stroke = '#ef4444' // OPNET Failure
              sw = 2.4
            } else if (running && util > 0.001) {
              if (util < 0.50) {
                stroke = '#10b981' // Normal (<50%): Emerald
                sw = 2.4
              } else if (util < 0.80) {
                stroke = '#f59e0b' // Moderate (50-80%): Amber
                sw = 3.2
              } else if (util < 0.95) {
                stroke = '#f97316' // Heavy (80-95%): Orange
                sw = 4.2
              } else {
                stroke = '#ef4444' // Saturated (>95%): Crimson Pulsing
                sw = 5.2
                pulseHeat = true
              }
            }

            const d0 = R + 20
            const peak = st ? Math.max(st.ab_bps || 0, st.ba_bps || 0) : 0
            const lbl = { paintOrder: 'stroke' as const, stroke: 'hsl(var(--background))', strokeWidth: 3 }
            const pLabels = !running && !est && !down && l.params ? [
              l.params.delay && l.params.delay !== '0ms' ? l.params.delay : '',
              l.params.loss ? `${l.params.loss}%` : '',
              l.params.bw && l.params.bw !== 1000 && l.params.bw !== 100 ? `${l.params.bw}M` : '',
            ].filter(Boolean).join(' · ') : ''
            return (
              <g key={lid} data-link={lid} className="cursor-pointer group">
                <line x1={g.x1} y1={g.y1} x2={g.x2} y2={g.y2} stroke={stroke} strokeWidth={sw} strokeLinecap="round"
                  strokeDasharray={est ? '2 5' : down ? '6 5' : undefined}
                  className={cn('pointer-events-none transition-all duration-300', pulseHeat && 'animate-pulse')} />
                <line x1={g.x1} y1={g.y1} x2={g.x2} y2={g.y2} stroke="transparent" strokeWidth={16} />
                <text x={g.x1 + g.ux * d0 + g.nx * 9} y={g.y1 + g.uy * d0 + g.ny * 9 + 3} textAnchor="middle" className="pointer-events-none fill-muted-foreground font-mono text-[9px]" style={lbl}>eth{l.a.port}</text>
                <text x={g.x2 - g.ux * d0 + g.nx * 9} y={g.y2 - g.uy * d0 + g.ny * 9 + 3} textAnchor="middle" className="pointer-events-none fill-muted-foreground font-mono text-[9px]" style={lbl}>eth{l.b.port}</text>
                {running && peak > 0 && !down && (
                  <text x={(g.x1 + g.x2) / 2 - g.nx * 10} y={(g.y1 + g.y2) / 2 - g.ny * 10 + 3} textAnchor="middle" className="pointer-events-none fill-foreground font-mono text-[9.5px] font-bold" style={lbl}>
                    {fmtBps(peak)} {util >= 0.05 && `(${Math.round(util * 100)}%)`}
                  </text>
                )}
                {down && (
                  <g transform={`translate(${(g.x1 + g.x2) / 2}, ${(g.y1 + g.y2) / 2})`} className="pointer-events-none">
                    <rect x="-26" y="-8" width="52" height="16" rx="4" fill="#7f1d1d" stroke="#ef4444" strokeWidth="1" />
                    <text textAnchor="middle" dy="3.5" fontSize="9" fill="#fca5a5" fontFamily="monospace" fontWeight="bold">✂ UZILGAN</text>
                  </g>
                )}
                {pLabels && <text x={(g.x1 + g.x2) / 2 - g.nx * 10} y={(g.y1 + g.y2) / 2 - g.ny * 10 + 3} textAnchor="middle" className="pointer-events-none fill-muted-foreground font-mono text-[9px]" style={lbl}>{pLabels}</text>}
                {est && <text x={(g.x1 + g.x2) / 2 + g.nx * 12} y={(g.y1 + g.y2) / 2 + g.ny * 12 + 3} textAnchor="middle"
                  className={cn('pointer-events-none font-mono text-[9.5px]', est.ok ? 'fill-muted-foreground' : 'fill-destructive')} style={lbl}>
                  {est.ok ? `MCS${est.mcs} · ~${Math.round(est.thr_mbps)} Mb/s · ${Math.round(est.distance_m)} m` : `signal yo'q · ${Math.round(est.distance_m)} m`}</text>}
              </g>
            )
          })}
          <g ref={pktRef} className="pointer-events-none" />
          {/* qurilmalar */}
          {Object.entries(project.devices).map(([name, d]) => {
            const isDirectSel = selection?.kind === 'device' && selection.id === name
            const isMultiSel = selection?.kind === 'multi' && selection.ids.includes(name)
            const isMarqueeSel = marqueeHighlighted.includes(name)
            const sel = isDirectSel || isMultiSel || isMarqueeSel
            const isPingSrc = pingSrc === name
            const ips = Object.values((d.config?.interfaces || {}) as Record<string, { ip?: string }>).map((i) => i.ip).filter(Boolean) as string[]
            const isPhone = d.type === 'ipphone' || d.type === 'smartphone'
            const phoneExt = d.config?.extension || (isPhone ? String(100 + d.id) : null)
            const isWifiCapable = d.type === 'laptop' || d.type === 'smartphone' || d.type === 'tablet'
            const wifiLinks = Object.values(project.links).filter(
              (l) => (l.a.dev === name || l.b.dev === name) && l.params?.medium === 'wifi' && l.up !== false
            )
            const isWifiConnected = isWifiCapable && (wifiLinks.length > 0 || !!d.config?.wifi_associated_ap)
            const lbl = { paintOrder: 'stroke' as const, stroke: 'hsl(var(--background))', strokeWidth: 3 }
            return (
              <g key={name} data-dev={name} transform={`translate(${d.x},${d.y})`} className="group cursor-pointer">
                <title>{`${name} (${devLabel(d.type)})${isPhone && phoneExt ? ` · Ext: ${phoneExt}` : ''}${isWifiConnected ? ' · Wi-Fi faol' : ''}`}</title>
                {isPingSrc && (
                  <circle r={R + 10} fill="none" stroke="#10b981" strokeWidth={2.5} strokeDasharray="5 3" className="animate-pulse" />
                )}
                <circle
                  r={R + 7}
                  fill="none"
                  stroke={linkSrc === name ? 'hsl(var(--success))' : isPingSrc ? '#10b981' : isMultiSel || isMarqueeSel ? '#38bdf8' : sel ? 'hsl(var(--foreground))' : 'none'}
                  strokeWidth={sel || linkSrc === name || isPingSrc ? 1.8 : 0}
                  strokeDasharray={sel ? '4 3' : undefined}
                />
                <circle
                  r={R}
                  fill="hsl(var(--card))"
                  stroke={isPingSrc ? '#10b981' : isMultiSel || isMarqueeSel ? '#38bdf8' : 'hsl(var(--border))'}
                  strokeWidth={isMultiSel || isMarqueeSel ? 2 : 1.5}
                  className="transition-[stroke] group-hover:stroke-[hsl(var(--foreground)/0.6)]"
                />
                <g transform="translate(-17,-17) scale(0.708)" fill="none" stroke="hsl(var(--foreground))" strokeWidth={2.4} strokeLinecap="round" strokeLinejoin="round"
                  style={{ color: 'hsl(var(--foreground))' }} dangerouslySetInnerHTML={{ __html: d.type === 'server' && d.config?.role ? getServerIconHtml(d.config.role) : (ICON_PATHS[d.type] || ICON_PATHS.host) }} />
                {running && <circle cx={R * 0.72} cy={-R * 0.72} r={4.5} fill="hsl(var(--success))" stroke="hsl(var(--background))" strokeWidth={1.5} />}
                {isPhone && <circle cx={-R * 0.72} cy={-R * 0.72} r={4} fill="#38bdf8" stroke="hsl(var(--background))" strokeWidth={1.5} />}
                {isWifiConnected && (
                  <circle
                    cx={isPhone ? -R * 0.72 : -R * 0.72}
                    cy={isPhone ? R * 0.72 : -R * 0.72}
                    r={4}
                    fill="#0ea5e9"
                    stroke="hsl(var(--background))"
                    strokeWidth={1.5}
                  />
                )}
                <text y={R + 17} textAnchor="middle" className="fill-foreground text-[12.5px] font-semibold" style={lbl}>{name}</text>
                {ips.length > 0 ? (
                  <text y={R + 30} textAnchor="middle" className="fill-muted-foreground font-mono text-[10.5px]" style={lbl}>{ips[0]}{ips.length > 1 ? ` +${ips.length - 1}` : ''}</text>
                ) : isPhone && phoneExt ? (
                  <text y={R + 30} textAnchor="middle" className="fill-sky-400 font-mono text-[10.5px]" style={lbl}>ext: {phoneExt}</text>
                ) : isWifiConnected ? (
                  <text y={R + 30} textAnchor="middle" className="fill-sky-400 font-mono text-[10px]" style={lbl}>📶 Wi-Fi</text>
                ) : null}
              </g>
            )
          })}
          {ghost && linkSrc && project.devices[linkSrc] && (
            <line x1={project.devices[linkSrc].x} y1={project.devices[linkSrc].y} x2={ghost.x} y2={ghost.y} stroke="hsl(var(--success))" strokeWidth={2} strokeDasharray="5 4" className="pointer-events-none" />
          )}

          {/* Marquee Ramkasi (Box Selection overlay) */}
          {marqueeBox && (
            <rect
              x={marqueeBox.x}
              y={marqueeBox.y}
              width={marqueeBox.width}
              height={marqueeBox.height}
              fill="rgba(56, 189, 248, 0.12)"
              stroke="#38bdf8"
              strokeWidth={1.5}
              strokeDasharray="4 3"
              rx={2}
              className="pointer-events-none"
            />
          )}
        </g>
      </svg>
      {/* Guruhlab tanlanganda suzuvchi asboblar paneli (Floating Alignment & Action Toolbar) */}
      {selection?.kind === 'multi' && selection.ids.length > 1 && (
        <div className="absolute top-3 left-1/2 -translate-x-1/2 z-20 flex items-center gap-1.5 rounded-lg border bg-card/95 px-3 py-1.5 shadow-2xl backdrop-blur animate-in fade-in slide-in-from-top-2 duration-150 select-none">
          <div className="flex items-center gap-1.5 mr-1.5 pr-2 border-r border-border/70 text-xs font-medium text-foreground">
            <Layers className="h-3.5 w-3.5 text-primary" />
            <span>{selection.ids.length} ta tanlandi</span>
          </div>

          <div className="flex items-center gap-0.5">
            <Button variant="ghost" size="icon" className="h-7 w-7 text-xs font-mono" onClick={() => handleAlign('left')} title="Chapga tekislash (⇤)">
              ⇤
            </Button>
            <Button variant="ghost" size="icon" className="h-7 w-7 text-xs font-mono" onClick={() => handleAlign('center')} title="Gorizontal markazga tekislash (⇥⇤)">
              ⇥⇤
            </Button>
            <Button variant="ghost" size="icon" className="h-7 w-7 text-xs font-mono" onClick={() => handleAlign('right')} title="O'ngga tekislash (⇥)">
              ⇥
            </Button>
            <div className="mx-0.5 h-3.5 w-px bg-border/60" />
            <Button variant="ghost" size="icon" className="h-7 w-7 text-xs font-mono" onClick={() => handleAlign('top')} title="Yuqoriga tekislash (⇡)">
              ⇡
            </Button>
            <Button variant="ghost" size="icon" className="h-7 w-7 text-xs font-mono" onClick={() => handleAlign('middle')} title="Vertikal o'rtaga tekislash (⇣⇡)">
              ⇣⇡
            </Button>
            <Button variant="ghost" size="icon" className="h-7 w-7 text-xs font-mono" onClick={() => handleAlign('bottom')} title="Pastga tekislash (⇣)">
              ⇣
            </Button>
          </div>

          {selection.ids.length >= 3 && (
            <>
              <div className="mx-0.5 h-3.5 w-px bg-border/60" />
              <Button variant="ghost" size="icon" className="h-7 w-7 text-xs font-mono" onClick={() => handleDistribute('horizontal')} title="Gorizontal bir tekis taqsimlash (↔)">
                ↔
              </Button>
              <Button variant="ghost" size="icon" className="h-7 w-7 text-xs font-mono" onClick={() => handleDistribute('vertical')} title="Vertikal bir tekis taqsimlash (↕)">
                ↕
              </Button>
            </>
          )}

          <div className="mx-1 h-3.5 w-px bg-border/70" />
          <Button
            variant="ghost"
            size="icon"
            className="h-7 w-7 text-destructive hover:bg-destructive/10"
            onClick={() => removeDevices(selection.ids)}
            title="Tanlangan barcha qurilmalarni o'chirish (Delete)"
          >
            <Trash2 className="h-3.5 w-3.5" />
          </Button>
          <Button
            variant="ghost"
            size="icon"
            className="h-7 w-7 text-muted-foreground hover:bg-muted"
            onClick={() => select(null)}
            title="Tanlashni bekor qilish (Esc)"
          >
            <X className="h-3.5 w-3.5" />
          </Button>
        </div>
      )}
      {hint && <div className="glass pointer-events-none absolute left-3 top-12 rounded-md px-3 py-1.5 text-xs text-muted-foreground">{hint}</div>}
      {!Object.keys(project.devices).length && (
        <div className="pointer-events-none absolute inset-0 grid place-items-center text-center text-sm leading-7 text-muted-foreground">
          <div>Chapdagi paneldan qurilma tanlang va shu yerga bosing.<br />Kabel: <span className="kbd">C</span> — ikki qurilmani ketma-ket bosing. Qurilmaga kirish: ikki marta bosing.</div>
        </div>
      )}
      <div className="pointer-events-none absolute bottom-3 left-3 flex flex-col gap-1 font-mono text-[10.5px] text-muted-foreground">
        <i className="block h-1.5 border border-t-0 border-muted-foreground" style={{ width: scale.px }} />
        <span>{scale.label}</span>
      </div>

      {/* Cisco Simulation Controller: Play / Pause / Step / Speed */}
      <div className="absolute bottom-3 left-1/2 -translate-x-1/2 flex items-center gap-1.5 rounded-lg border bg-card/90 px-3 py-1.5 shadow-xl backdrop-blur select-none">
        <div className="flex items-center gap-1.5 mr-1">
          <span
            className={cn(
              "inline-block h-2 w-2 rounded-full",
              simPaused ? "bg-amber-400" : "bg-emerald-400 animate-pulse"
            )}
          />
          <span className="text-[10.5px] font-medium text-muted-foreground hidden sm:inline">
            {simPaused ? "Pauzada" : "Simulyatsiya"}
          </span>
        </div>

        <Button
          variant="ghost"
          size="icon"
          className="h-7 w-7"
          onClick={() => setSimPaused(!simPaused)}
          title={simPaused ? "Davom ettirish (Play)" : "To'xtatish (Pause)"}
        >
          {simPaused ? <Play className="h-4 w-4 text-emerald-400 fill-emerald-400" /> : <Pause className="h-4 w-4" />}
        </Button>

        <Button
          variant="ghost"
          size="icon"
          className="h-7 w-7"
          disabled={!simPaused}
          onClick={stepForward}
          title="Qadamma-qadam oldinga (Step Forward)"
        >
          <SkipForward className="h-4 w-4" />
        </Button>

        <div className="mx-1 h-4 w-px bg-border" />
        <span className="text-[11px] font-medium text-muted-foreground">Tezlik:</span>
        {[0.5, 1, 2].map((sp) => (
          <button
            key={sp}
            onClick={() => setSimSpeed(sp)}
            className={cn(
              "rounded px-1.5 py-0.5 text-[11px] font-mono transition-colors",
              simSpeed === sp ? "bg-primary text-primary-foreground font-bold" : "text-muted-foreground hover:bg-muted"
            )}
          >
            {sp}x
          </button>
        ))}

        <div className="mx-1 h-4 w-px bg-border" />
        <Button
          variant={mode === 'ping' ? 'secondary' : 'ghost'}
          size="sm"
          className={cn(
            "h-7 px-2 text-[11px] font-medium gap-1.5 transition-colors",
            mode === 'ping' && "bg-emerald-500/20 text-emerald-400 border border-emerald-500/40"
          )}
          onClick={() => setMode(mode === 'ping' ? 'select' : 'ping')}
          title="Tezkor Ping (Simple PDU sinovi, P tugmasi)"
        >
          <Radio className="h-3.5 w-3.5 text-emerald-400" />
          <span>Ping (PDU)</span>
        </Button>

        <div className="mx-1 h-4 w-px bg-border" />
        {/* Zonalar: O'chiq | Subnet | VLAN | Barchasi */}
        <Button
          variant={zoneMode !== 'none' ? 'secondary' : 'ghost'}
          size="sm"
          className={cn(
            "h-7 px-2 text-[11px] font-medium gap-1.5 transition-colors",
            zoneMode !== 'none' && "bg-primary/15 text-primary border border-primary/30"
          )}
          onClick={() => {
            const nextMode: ZoneMode = zoneMode === 'none' ? 'subnet' : zoneMode === 'subnet' ? 'vlan' : zoneMode === 'vlan' ? 'all' : 'none'
            setZoneMode(nextMode)
            const labels: Record<ZoneMode, string> = { none: "Zonalar o'chirildi", subnet: "Subnet zonalari yoqildi", vlan: "VLAN zonalari yoqildi", all: "Barcha zonalar yoqildi" }
            toast(labels[nextMode], 'ok')
          }}
          title="Zonalar qatlamini almashtirish (Subnet / VLAN / Barchasi / O'chiq)"
        >
          <Layers className="h-3.5 w-3.5 text-primary" />
          <span>Zonalar: {zoneMode === 'none' ? "O'chiq" : zoneMode === 'subnet' ? 'Subnet' : zoneMode === 'vlan' ? 'VLAN' : 'Barchasi'}</span>
        </Button>

        {/* Marquee Box Selection Tool */}
        <Button
          variant={boxSelectTool ? 'secondary' : 'ghost'}
          size="sm"
          className={cn(
            "h-7 px-2 text-[11px] font-medium gap-1.5 transition-colors",
            boxSelectTool && "bg-sky-500/20 text-sky-400 border border-sky-500/40"
          )}
          onClick={() => {
            setBoxSelectTool(!boxSelectTool)
            toast(!boxSelectTool ? "Ramka orqali tanlash rejimi yoqildi (yoki Shift+Drag)" : "Oddiy ko'chirish rejimi", 'ok')
          }}
          title="To'rtburchak ramka (Marquee box) orqali guruhlab tanlash (yoki Shift tugmasini bosib torting)"
        >
          <BoxSelect className="h-3.5 w-3.5 text-sky-400" />
          <span className="hidden sm:inline">Ramka</span>
        </Button>

        <div className="mx-1 h-4 w-px bg-border" />

        {/* Avto-tekislash (Auto-Layout) menyusi */}
        <div className="relative">
          <Button
            variant={layoutMenuOpen ? 'secondary' : 'ghost'}
            size="sm"
            className={cn(
              "h-7 px-2 text-[11px] font-medium gap-1.5 transition-colors",
              layoutMenuOpen && "bg-indigo-500/20 text-indigo-400 border border-indigo-500/40"
            )}
            onClick={() => setLayoutMenuOpen(!layoutMenuOpen)}
            title="Topologiyani avto-tekislash (Auto-Layout) menyusi"
          >
            <Sparkles className="h-3.5 w-3.5 text-indigo-400" />
            <span>Avto-tekislash</span>
            <ChevronDown className={cn("h-3 w-3 transition-transform text-muted-foreground", layoutMenuOpen && "rotate-180")} />
          </Button>

          {layoutMenuOpen && (
            <div
              className="absolute bottom-full mb-2 right-0 sm:left-1/2 sm:-translate-x-1/2 min-w-[280px] rounded-lg border bg-popover/95 p-1.5 shadow-2xl backdrop-blur animate-in fade-in slide-in-from-bottom-2 z-50 flex flex-col gap-1"
              onClick={(e) => e.stopPropagation()}
            >
              <div className="px-2 py-1 text-[10.5px] font-semibold text-muted-foreground border-b border-border/50 flex items-center justify-between">
                <span>Avto-tekislash (Auto-Layout)</span>
                <span className="text-[9.5px] text-indigo-400 font-mono">60fps silliq</span>
              </div>
              <button
                type="button"
                className="flex items-center gap-2.5 rounded-md px-2.5 py-1.5 text-xs text-left hover:bg-accent hover:text-accent-foreground transition-colors group cursor-pointer"
                onClick={() => {
                  setLayoutMenuOpen(false)
                  handleAutoLayout('hierarchical')
                }}
              >
                <span className="text-sm">📐</span>
                <div className="flex flex-col">
                  <span className="font-medium text-foreground">Qatlamli (Hierarchical)</span>
                  <span className="text-[10px] text-muted-foreground">Spine/Core ➔ Leaf/Dist ➔ Host/Access</span>
                </div>
              </button>
              <button
                type="button"
                className="flex items-center gap-2.5 rounded-md px-2.5 py-1.5 text-xs text-left hover:bg-accent hover:text-accent-foreground transition-colors group cursor-pointer"
                onClick={() => {
                  setLayoutMenuOpen(false)
                  handleAutoLayout('force')
                }}
              >
                <span className="text-sm">🌐</span>
                <div className="flex flex-col">
                  <span className="font-medium text-foreground">Kuchli (Force-Directed)</span>
                  <span className="text-[10px] text-muted-foreground">Fruchterman-Reingold fizika simulyatsiyasi</span>
                </div>
              </button>
              <button
                type="button"
                className="flex items-center gap-2.5 rounded-md px-2.5 py-1.5 text-xs text-left hover:bg-accent hover:text-accent-foreground transition-colors group cursor-pointer"
                onClick={() => {
                  setLayoutMenuOpen(false)
                  handleAutoLayout('circular')
                }}
              >
                <span className="text-sm">⭕</span>
                <div className="flex flex-col">
                  <span className="font-medium text-foreground">Halqa (Circular)</span>
                  <span className="text-[10px] text-muted-foreground">Ring va doiraviy topologiyalar uchun</span>
                </div>
              </button>
            </div>
          )}
        </div>
      </div>

      <div className="absolute bottom-3 right-3 flex gap-1.5">
        <Button variant="outline" size="icon" className="glass" onClick={() => zoomAt(1.2)} title="Kattalashtirish"><Plus /></Button>
        <Button variant="outline" size="icon" className="glass" onClick={() => zoomAt(1 / 1.2)} title="Kichiklashtirish"><Minus /></Button>
        <Button variant="outline" size="icon" className="glass" onClick={fit} title="Hammasini ko'rsatish (F)"><Maximize2 /></Button>
      </div>
    </div>
  )
}

function createDropBadge(layer: SVGElement, x: number, y: number, p: any) {
  const g = document.createElementNS('http://www.w3.org/2000/svg', 'g')
  g.setAttribute('class', 'packet-drop-badge')
  g.setAttribute('transform', `translate(${x}, ${y})`)
  g.setAttribute('style', 'cursor: pointer; pointer-events: auto;')

  // Qizil to'lqin halqasi (Ripple ring animation)
  const ripple = document.createElementNS('http://www.w3.org/2000/svg', 'circle')
  ripple.setAttribute('r', '8')
  ripple.setAttribute('fill', 'none')
  ripple.setAttribute('stroke', '#ef4444')
  ripple.setAttribute('stroke-width', '2')

  const animR = document.createElementNS('http://www.w3.org/2000/svg', 'animate')
  animR.setAttribute('attributeName', 'r')
  animR.setAttribute('values', '6;24')
  animR.setAttribute('dur', '1.2s')
  animR.setAttribute('repeatCount', 'indefinite')
  ripple.appendChild(animR)

  const animOp = document.createElementNS('http://www.w3.org/2000/svg', 'animate')
  animOp.setAttribute('attributeName', 'opacity')
  animOp.setAttribute('values', '1;0')
  animOp.setAttribute('dur', '1.2s')
  animOp.setAttribute('repeatCount', 'indefinite')
  ripple.appendChild(animOp)
  g.appendChild(ripple)

  // Asosiy qizil nishon doirasi
  const badge = document.createElementNS('http://www.w3.org/2000/svg', 'circle')
  badge.setAttribute('r', '9')
  badge.setAttribute('fill', '#ef4444')
  badge.setAttribute('stroke', '#ffffff')
  badge.setAttribute('stroke-width', '1.5')
  badge.setAttribute('style', 'filter: drop-shadow(0 0 6px #ef4444);')
  g.appendChild(badge)

  // Oq '✕' belgisi
  const cross = document.createElementNS('http://www.w3.org/2000/svg', 'text')
  cross.setAttribute('x', '0')
  cross.setAttribute('y', '3.5')
  cross.setAttribute('text-anchor', 'middle')
  cross.setAttribute('fill', '#ffffff')
  cross.setAttribute('font-size', '10')
  cross.setAttribute('font-weight', 'bold')
  cross.setAttribute('font-family', 'sans-serif')
  cross.setAttribute('style', 'pointer-events: none; user-select: none;')
  cross.textContent = '✕'
  g.appendChild(cross)

  // DROP yorliq plakati
  const pill = document.createElementNS('http://www.w3.org/2000/svg', 'rect')
  pill.setAttribute('x', '-22')
  pill.setAttribute('y', '-22')
  pill.setAttribute('width', '44')
  pill.setAttribute('height', '14')
  pill.setAttribute('rx', '3')
  pill.setAttribute('fill', '#dc2626')
  pill.setAttribute('stroke', '#ffffff')
  pill.setAttribute('stroke-width', '0.8')
  g.appendChild(pill)

  const pillText = document.createElementNS('http://www.w3.org/2000/svg', 'text')
  pillText.setAttribute('x', '0')
  pillText.setAttribute('y', '-12')
  pillText.setAttribute('text-anchor', 'middle')
  pillText.setAttribute('fill', '#ffffff')
  pillText.setAttribute('font-size', '8')
  pillText.setAttribute('font-weight', 'bold')
  pillText.setAttribute('font-family', 'monospace')
  pillText.setAttribute('style', 'pointer-events: none; user-select: none;')
  pillText.textContent = '✕ DROP'
  g.appendChild(pillText)

  // Tooltip
  const title = document.createElementNS('http://www.w3.org/2000/svg', 'title')
  title.textContent = `Paket Yo'qotildi (Drop): ${p.proto} · Queue Overflow / Bufferbloat (PDU Inspektori uchun bosing)`
  g.appendChild(title)

  g.onclick = (e) => {
    e.stopPropagation()
    openWin('pdu', `pkt-drop-${Date.now()}`, { arg: { ...p, dropped: true }, w: 820, h: 580 })
  }

  layer.appendChild(g)

  // 2.2 soniyadan so'ng asta-sekin yo'qolish
  setTimeout(() => {
    g.style.transition = 'opacity 0.4s'
    g.style.opacity = '0'
    setTimeout(() => g.remove(), 400)
  }, 2200)
}
