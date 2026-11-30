import { useEffect, useState } from 'react'
import {
  ArrowLeft,
  ArrowRight,
  Code,
  Eye,
  Globe,
  Home,
  RefreshCw,
} from 'lucide-react'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { api, formatApiError } from '@/lib/api'
import { useStore } from '@/lib/store'
import { cn } from '@/lib/utils'

export function BrowserPane({ name }: { name: string }) {
  const project = useStore((s) => s.project)
  const isRunning = useStore((s) => s.status.running)

  const [url, setUrl] = useState('http://web.lab')
  const [currentUrl, setCurrentUrl] = useState('http://web.lab')
  const [history, setHistory] = useState<string[]>(['http://web.lab'])
  const [histIdx, setHistIdx] = useState(0)

  const [loading, setLoading] = useState(false)
  const [statusInfo, setStatusInfo] = useState<{ status: number; text: string; timeMs: number; ip: string } | null>(null)
  const [content, setContent] = useState<string>('')
  const [isError, setIsError] = useState(false)
  const [viewMode, setViewMode] = useState<'preview' | 'source'>('preview')

  const bookmarks = [
    { label: '🌐 web.lab', url: 'http://web.lab' },
    { label: '🌐 10.0.1.10', url: 'http://10.0.1.10' },
    { label: 'ℹ️ About', url: 'http://web.lab/about.html' },
    { label: '🎨 style.css', url: 'http://web.lab/style.css' },
  ]

  const navigateTo = async (targetUrl: string, addToHist = true) => {
    let clean = targetUrl.trim()
    if (!clean.startsWith('http://') && !clean.startsWith('https://')) {
      clean = 'http://' + clean
    }

    setUrl(clean)
    setCurrentUrl(clean)
    setLoading(true)
    setIsError(false)

    if (addToHist) {
      const nextHist = [...history.slice(0, histIdx + 1), clean]
      setHistory(nextHist)
      setHistIdx(nextHist.length - 1)
    }

    const t0 = performance.now()

    try {
      // 1. Parse URL
      const urlObj = new URL(clean)
      const hostname = urlObj.hostname
      const path = urlObj.pathname === '/' ? 'index.html' : urlObj.pathname.replace(/^\//, '')

      // 2. Resolve domain if needed
      let targetIp = hostname

      // Look for DNS in project
      if (hostname.endsWith('.lab') || !/^\d+\.\d+\.\d+\.\d+$/.test(hostname)) {
        for (const dev of Object.values(project.devices)) {
          const records = dev.config?.services?.dns?.records
          if (records && Array.isArray(records)) {
            const match = records.find((r: any) => r.name.toLowerCase() === hostname.toLowerCase())
            if (match) {
              targetIp = match.value
              break
            }
          }
        }
      }

      // 3. Find server device in project
      let targetServerName: string | null = null
      let targetServerDev: any = null

      for (const [devName, dev] of Object.entries(project.devices)) {
        // Match by interface IP
        const ifs = dev.config?.interfaces || {}
        for (const ifc of Object.values(ifs) as any[]) {
          if (ifc.ip && ifc.ip.split('/')[0] === targetIp) {
            targetServerName = devName
            targetServerDev = dev
            break
          }
        }
        if (targetServerName) break

        // Match by device name directly (e.g. srv1)
        if (devName.toLowerCase() === hostname.toLowerCase()) {
          targetServerName = devName
          targetServerDev = dev
          break
        }
      }

      // If still not found, check if any server has web role or role === 'web'
      if (!targetServerDev) {
        for (const [devName, dev] of Object.entries(project.devices)) {
          if (dev.type === 'server' && (dev.config?.role === 'web' || dev.config?.services?.http?.enabled)) {
            targetServerName = devName
            targetServerDev = dev
            break
          }
        }
      }

      // If network is running and backend API is reachable:
      if (isRunning && targetServerName) {
        try {
          const res = await api.post(`/api/device/${targetServerName}/services/http/request`, {
            url: urlObj.pathname,
            method: 'GET',
          })
          const t1 = performance.now()
          setStatusInfo({
            status: res.status || 200,
            text: res.status === 200 ? 'OK' : 'Not Found',
            timeMs: Math.round(t1 - t0) + 1,
            ip: targetIp,
          })
          setContent(res.body || '')
          return
        } catch {
          // fallback to client-side emulation
        }
      }

      // Client-side emulation:
      const t1 = performance.now()
      if (!targetServerDev) {
        setIsError(true)
        setStatusInfo({ status: 0, text: 'ERR_NAME_NOT_RESOLVED', timeMs: Math.round(t1 - t0), ip: targetIp })
        setContent(`
          <div style="font-family: -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, sans-serif; padding: 3rem 2rem; max-width: 600px; margin: 0 auto; color: #f8fafc; text-align: center;">
            <div style="font-size: 3rem; margin-bottom: 1rem;">🌐❌</div>
            <h2 style="color: #f87171; margin-bottom: 0.5rem;">Bu sahifani ochib bo'lmadi</h2>
            <p style="color: #94a3b8; font-size: 14px; line-height: 1.6;">
              <strong>${hostname}</strong> serveri topilmadi. DNS sozlamalari yoki server IP manzilini tekshiring.
            </p>
            <div style="margin-top: 1.5rem; padding: 1rem; background: #1e293b; border-radius: 8px; font-family: monospace; font-size: 12px; color: #cbd5e1; text-align: left;">
              Xato kodi: <code>DNS_PROBE_FINISHED_NXDOMAIN</code><br>
              So'ralgan manzil: <code>${clean}</code>
            </div>
          </div>
        `)
        return
      }

      const httpCfg = targetServerDev.config?.services?.http
      if (httpCfg && httpCfg.enabled === false) {
        setStatusInfo({ status: 0, text: 'ERR_CONNECTION_REFUSED', timeMs: Math.round(t1 - t0), ip: targetIp })
        setContent(`
          <div style="font-family: -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, sans-serif; padding: 3rem 2rem; max-width: 600px; margin: 0 auto; color: #f8fafc; text-align: center;">
            <div style="font-size: 3rem; margin-bottom: 1rem;">🔌❌</div>
            <h2 style="color: #fbbf24; margin-bottom: 0.5rem;">Ulanish rad etildi (Connection Refused)</h2>
            <p style="color: #94a3b8; font-size: 14px; line-height: 1.6;">
              <strong>${targetServerName}</strong> (${targetIp}) serverida HTTP xizmati (port 80) o'chirilgan yoki faol emas.
            </p>
            <div style="margin-top: 1.5rem; padding: 1rem; background: #1e293b; border-radius: 8px; font-family: monospace; font-size: 12px; color: #cbd5e1; text-align: left;">
              Xato kodi: <code>ERR_CONNECTION_REFUSED (Port 80 closed)</code>
            </div>
          </div>
        `)
        return
      }

      const files = httpCfg?.files || {}
      const fileData = files[path] || (path === 'index.html' ? files['index.html'] : undefined)

      if (fileData !== undefined) {
        setStatusInfo({ status: 200, text: 'OK', timeMs: Math.round(t1 - t0) + 1, ip: targetIp })
        setContent(fileData)
      } else {
        setStatusInfo({ status: 404, text: 'Not Found', timeMs: Math.round(t1 - t0) + 1, ip: targetIp })
        setContent(`
          <div style="font-family: -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, sans-serif; padding: 3rem 2rem; max-width: 600px; margin: 0 auto; color: #f8fafc; text-align: center;">
            <div style="font-size: 3rem; margin-bottom: 1rem;">🔍📄</div>
            <h2 style="color: #f87171; margin-bottom: 0.5rem;">404 Sahifa topilmadi</h2>
            <p style="color: #94a3b8; font-size: 14px; line-height: 1.6;">
              Serverda <code>/${path}</code> fayli mavjud emas.
            </p>
            <div style="margin-top: 1.5rem; padding: 1rem; background: #1e293b; border-radius: 8px; font-family: monospace; font-size: 12px; color: #cbd5e1; text-align: left;">
              Server: NetLab Enterprise HTTP Server<br>
              Status: <code>HTTP/1.1 404 Not Found</code>
            </div>
          </div>
        `)
      }
    } catch (e: unknown) {
      setStatusInfo({ status: 0, text: 'ERROR', timeMs: 0, ip: '' })
      setContent(`<p style="color:red;padding:2rem;">Xato: ${formatApiError(e)}</p>`)
    } finally {
      setLoading(false)
    }
  }

  // Load initial URL on mount
  useEffect(() => {
    navigateTo('http://web.lab', false)
  }, [])

  const goBack = () => {
    if (histIdx > 0) {
      const nextIdx = histIdx - 1
      setHistIdx(nextIdx)
      navigateTo(history[nextIdx], false)
    }
  }

  const goForward = () => {
    if (histIdx < history.length - 1) {
      const nextIdx = histIdx + 1
      setHistIdx(nextIdx)
      navigateTo(history[nextIdx], false)
    }
  }

  const reload = () => {
    navigateTo(currentUrl, false)
  }

  return (
    <div className="flex h-full flex-col bg-background text-foreground text-xs overflow-hidden">
      {/* 1. Browser Chrome / Toolbar */}
      <div className="shrink-0 border-b border-border/70 bg-muted/30 p-2 space-y-1.5">
        {/* Navigation & Address Bar */}
        <div className="flex items-center gap-1.5">
          <div className="flex items-center gap-0.5">
            <Button
              size="icon"
              variant="ghost"
              disabled={histIdx <= 0}
              className="h-7 w-7 text-muted-foreground hover:text-foreground"
              onClick={goBack}
              title="Orqaga (Back)"
            >
              <ArrowLeft className="h-3.5 w-3.5" />
            </Button>
            <Button
              size="icon"
              variant="ghost"
              disabled={histIdx >= history.length - 1}
              className="h-7 w-7 text-muted-foreground hover:text-foreground"
              onClick={goForward}
              title="Oldinga (Forward)"
            >
              <ArrowRight className="h-3.5 w-3.5" />
            </Button>
            <Button
              size="icon"
              variant="ghost"
              className="h-7 w-7 text-muted-foreground hover:text-foreground"
              onClick={reload}
              title="Qayta yuklash (Reload)"
            >
              <RefreshCw className={cn('h-3.5 w-3.5', loading && 'animate-spin')} />
            </Button>
            <Button
              size="icon"
              variant="ghost"
              className="h-7 w-7 text-muted-foreground hover:text-foreground"
              onClick={() => navigateTo('http://web.lab')}
              title="Bosh sahifa (Home)"
            >
              <Home className="h-3.5 w-3.5" />
            </Button>
          </div>

          {/* Address input */}
          <div className="flex flex-1 items-center gap-1.5 rounded-lg border border-border/70 bg-background px-2.5 shadow-inner">
            <Globe className="h-3.5 w-3.5 text-muted-foreground shrink-0" />
            <input
              type="text"
              className="h-7 flex-1 bg-transparent font-mono text-xs outline-none text-foreground placeholder:text-muted-foreground"
              placeholder="http://10.0.1.10 yoki http://web.lab"
              value={url}
              onChange={(e) => setUrl(e.target.value)}
              onKeyDown={(e) => e.key === 'Enter' && navigateTo(url)}
            />
            {statusInfo && statusInfo.status === 200 && (
              <Badge variant="outline" className="border-emerald-600/40 text-emerald-400 font-mono text-[9.5px] px-1 py-0">
                200 OK
              </Badge>
            )}
            {isError && (
              <Badge variant="destructive" className="font-mono text-[9.5px] px-1 py-0">
                ERR
              </Badge>
            )}
          </div>

          <Button size="sm" onClick={() => navigateTo(url)} className="h-7 text-xs bg-sky-600 hover:bg-sky-500 shrink-0">
            O'tish
          </Button>

          {/* View mode toggle */}
          <div className="flex items-center gap-0.5 bg-muted/60 p-0.5 rounded-md shrink-0">
            <button
              onClick={() => setViewMode('preview')}
              className={cn('px-2 py-1 text-[11px] rounded transition-colors', viewMode === 'preview' ? 'bg-background shadow-sm font-semibold' : 'text-muted-foreground')}
              title="Veb sahifa ko'rinishi"
            >
              <Eye className="h-3 w-3 inline mr-1" />
              Sahifa
            </button>
            <button
              onClick={() => setViewMode('source')}
              className={cn('px-2 py-1 text-[11px] rounded transition-colors', viewMode === 'source' ? 'bg-background shadow-sm font-semibold' : 'text-muted-foreground')}
              title="HTML Manba kodi"
            >
              <Code className="h-3 w-3 inline mr-1" />
              Manba
            </button>
          </div>
        </div>

        {/* Bookmarks Bar */}
        <div className="flex items-center gap-1.5 overflow-x-auto pt-0.5">
          <span className="text-[10px] uppercase font-semibold text-muted-foreground tracking-wider mr-1">Bookmarks:</span>
          {bookmarks.map((b) => (
            <button
              key={b.url}
              onClick={() => navigateTo(b.url)}
              className="inline-flex items-center gap-1 rounded px-2 py-0.5 text-[11px] font-mono text-muted-foreground hover:bg-accent hover:text-foreground transition-colors shrink-0"
            >
              {b.label}
            </button>
          ))}
        </div>
      </div>

      {/* 2. Web Viewport */}
      <div className="flex-1 relative overflow-hidden bg-slate-950">
        {loading && (
          <div className="absolute inset-0 z-10 flex items-center justify-center bg-background/50 backdrop-blur-xs">
            <div className="flex items-center gap-2 rounded-lg bg-card border border-border p-3 shadow-lg">
              <RefreshCw className="h-4 w-4 animate-spin text-primary" />
              <span className="text-xs font-medium">Sahifa yuklanmoqda...</span>
            </div>
          </div>
        )}

        {viewMode === 'preview' ? (
          <iframe
            key={currentUrl}
            title="NetLab Browser Viewport"
            srcDoc={content}
            className="h-full w-full border-none bg-slate-900"
            sandbox="allow-same-origin allow-scripts"
          />
        ) : (
          <div className="h-full w-full overflow-auto p-4 font-mono text-xs text-slate-200 bg-slate-950">
            <pre className="whitespace-pre-wrap">{content}</pre>
          </div>
        )}
      </div>

      {/* 3. Browser Status Footer */}
      <div className="shrink-0 flex items-center justify-between border-t border-border/60 bg-muted/20 px-3 py-1 text-[11px] text-muted-foreground">
        <div className="flex items-center gap-2">
          <span className="h-1.5 w-1.5 rounded-full bg-emerald-400 shadow-[0_0_4px_#34d399]" />
          <span>Veb-brauzer: {name} (Mijoz)</span>
          {statusInfo?.ip && <span className="font-mono text-foreground font-medium">→ Server: {statusInfo.ip}:80</span>}
        </div>
        {statusInfo && (
          <div className="flex items-center gap-3 font-mono text-[10px]">
            <span>Kechikish: {statusInfo.timeMs} ms</span>
            <span>Holat: {statusInfo.status} {statusInfo.text}</span>
          </div>
        )}
      </div>
    </div>
  )
}
