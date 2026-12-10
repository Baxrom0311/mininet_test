const DEFAULT_ERROR = "Noma'lum xatolik"
const LOC_PREFIXES = new Set(['body', 'query', 'path', 'header'])
const ERROR_KEYS = ['error', 'detail', 'message', 'msg', 'errors'] as const

function safeStringify(value: unknown): string {
  try {
    const json = JSON.stringify(value)
    return json && json !== '{}' && json !== '[]' ? json : ''
  } catch {
    return ''
  }
}

function cleanText(value: unknown): string {
  if (typeof value !== 'string') return ''
  const trimmed = value.trim()
  if (!trimmed || trimmed === '[object Object]' || trimmed === 'undefined' || trimmed === 'null') {
    return ''
  }
  return trimmed
}

function formatLoc(loc: unknown): string {
  if (!Array.isArray(loc)) return ''
  const parts = loc
    .filter((part, idx) => !(idx === 0 && typeof part === 'string' && LOC_PREFIXES.has(part)))
    .map((part) => (part == null ? '' : String(part).trim()))
    .filter(Boolean)
  return parts.join('.')
}

function formatValidationItem(item: unknown, seen: Set<unknown>): string {
  if (item == null) return ''
  if (typeof item === 'string') return cleanText(item)
  if (typeof item === 'number' || typeof item === 'boolean') return String(item)
  if (typeof item !== 'object') return ''
  if (seen.has(item)) return ''
  seen.add(item)

  const rec = item as Record<string, unknown>
  const locPath = formatLoc(rec.loc)
  const msg = extractMessage(rec.msg ?? rec.message ?? rec.error ?? rec.detail, seen)

  if (locPath && msg) return `${locPath}: ${msg}`
  if (msg) return msg
  if (locPath) return `${locPath}: Noto'g'ri qiymat`
  return safeStringify(rec)
}

function extractMessage(value: unknown, seen = new Set<unknown>()): string {
  if (value == null) return ''
  if (typeof value === 'string') return cleanText(value)
  if (typeof value === 'number' || typeof value === 'boolean') return String(value)
  if (typeof value !== 'object') return ''

  if (seen.has(value)) return ''
  seen.add(value)

  if (value instanceof Error) {
    const msg = cleanText(value.message)
    if (msg) return msg
    const rec = value as unknown as Record<string, unknown>
    return extractMessage(rec.detail ?? rec.error ?? rec.cause, seen)
  }

  if (Array.isArray(value)) {
    const items = Array.from(new Set(value.map((item) => formatValidationItem(item, seen)).filter(Boolean)))
    return items.join('; ')
  }

  const obj = value as Record<string, unknown>
  let hadErrorKey = false
  for (const key of ERROR_KEYS) {
    if (obj[key] !== undefined) {
      hadErrorKey = true
      const msg = extractMessage(obj[key], seen)
      if (msg) return msg
    }
  }

  const hasExtraKeys = Object.keys(obj).some((k) => !(ERROR_KEYS as readonly string[]).includes(k))
  if (hadErrorKey && !hasExtraKeys) return ''

  return safeStringify(obj)
}

export function formatApiError(err: unknown, fallback = DEFAULT_ERROR): string {
  const msg = extractMessage(err)
  if (msg) return msg
  const fb = cleanText(fallback)
  return fb || DEFAULT_ERROR
}

export async function readApiError(res: Response, fallback?: string): Promise<string> {
  const defaultMsg = cleanText(fallback) || `HTTP ${res.status}`
  let data: unknown = null
  try {
    if (typeof (res as unknown as { text?: unknown }).text === 'function') {
      const text = await res.text()
      const trimmed = text.trim()
      if (trimmed) {
        try {
          data = JSON.parse(trimmed)
        } catch {
          if (!trimmed.startsWith('<')) data = trimmed
        }
      }
    } else if (typeof (res as unknown as { json?: unknown }).json === 'function') {
      data = await res.json()
    }
  } catch {
    /* bo'sh yoki o'qilmagan javob */
  }
  return formatApiError(data, defaultMsg)
}

async function req<T>(method: string, url: string, body?: unknown, signal?: AbortSignal): Promise<T> {
  const opt: RequestInit = { method, headers: {}, signal }
  if (body !== undefined) { (opt.headers as Record<string, string>)['Content-Type'] = 'application/json'; opt.body = JSON.stringify(body) }
  let r: Response
  try { r = await fetch(url, opt) } catch (error) { if (signal?.aborted) throw error; throw new Error("Server bilan aloqa yo'q") }
  if (!r.ok) throw new Error(await readApiError(r, `HTTP ${r.status}`))
  let data: any = null
  try { data = await r.json() } catch { /* bo'sh javob */ }
  return data as T
}
export const api = {
  get: <T = any>(u: string, signal?: AbortSignal) => req<T>('GET', u, undefined, signal),
  post: <T = any>(u: string, b: unknown = {}, signal?: AbortSignal) => req<T>('POST', u, b, signal),
  put: <T = any>(u: string, b: unknown) => req<T>('PUT', u, b),
  patch: <T = any>(u: string, b: unknown) => req<T>('PATCH', u, b),
  del: <T = any>(u: string) => req<T>('DELETE', u),
}
export const wsUrl = (path: string) => (location.protocol === 'https:' ? 'wss://' : 'ws://') + location.host + path
