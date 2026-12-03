import type { ConverterFormat } from './topologyConverters'

type MountListener = () => void
type ConverterOpenRequest = { tab: 'export' | 'import'; format?: ConverterFormat }

let paletteHandler: ((v: boolean) => void) | null = null
let palettePending = false
const paletteListeners = new Set<MountListener>()

/** Buyruqlar palitrasini lazy-yuklash va ochish boshqaruvchisi. */
export const paletteState = {
  open(v = true) {
    if (paletteHandler) {
      paletteHandler(v)
    } else if (v) {
      palettePending = true
      paletteListeners.forEach((fn) => fn())
    }
  },
  register(fn: (v: boolean) => void) {
    paletteHandler = fn
    if (palettePending) {
      palettePending = false
      fn(true)
    }
    return () => {
      if (paletteHandler === fn) paletteHandler = null
    }
  },
  onMountRequest(fn: MountListener) {
    paletteListeners.add(fn)
    return () => {
      paletteListeners.delete(fn)
    }
  },
}

let converterHandler: ((initialTab?: 'export' | 'import', initialFormat?: ConverterFormat) => void) | null = null
let converterPending: ConverterOpenRequest | null = null
const converterListeners = new Set<MountListener>()

/** Topologiya konverter modalini lazy-yuklash va ochish boshqaruvchisi. */
export const converterModalState = {
  open(initialTab: 'export' | 'import' = 'export', initialFormat?: ConverterFormat) {
    if (converterHandler) {
      converterHandler(initialTab, initialFormat)
    } else {
      converterPending = { tab: initialTab, format: initialFormat }
      converterListeners.forEach((fn) => fn())
    }
  },
  register(fn: (initialTab?: 'export' | 'import', initialFormat?: ConverterFormat) => void) {
    converterHandler = fn
    if (converterPending) {
      const req = converterPending
      converterPending = null
      fn(req.tab, req.format)
    }
    return () => {
      if (converterHandler === fn) converterHandler = null
    }
  },
  onMountRequest(fn: MountListener) {
    converterListeners.add(fn)
    return () => {
      converterListeners.delete(fn)
    }
  },
}
