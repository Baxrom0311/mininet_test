import { useEffect, useMemo, useState } from 'react'
import {
  CheckCircle2,
  Clock,
  Code,
  Download,
  Eye,
  FileText,
  Globe,
  HardDrive,
  Key,
  Lock,
  Mail,
  Plus,
  RefreshCw,
  Search,
  Send,
  Server,
  Shield,
  Trash2,
  User,
  Wifi,
} from 'lucide-react'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Checkbox } from '@/components/ui/checkbox'
import { Field, Input, Textarea } from '@/components/ui/input'
import { Select } from '@/components/ui/select'
import { DataTable } from '@/components/ui/table'
import { toast } from '@/components/ui/toast'
import { api, formatApiError } from '@/lib/api'
import {
  running,
  saveDeviceConfig,
  SERVER_ROLE_PRESETS,
  serverRoleLabel,
  setServerPreset,
  useStore,
} from '@/lib/store'
import type {
  AaaNasClient,
  AaaUser,
  DhcpPoolConfig,
  ServerRole,
  ServerServicesConfig,
  SyslogEvent,
  TftpFile,
} from '@/lib/types'
import { cn } from '@/lib/utils'

type ServiceTab = 'http' | 'dns' | 'dhcp' | 'syslog' | 'ntp' | 'tftp' | 'aaa' | 'mail'

const SERVICE_TABS: { id: ServiceTab; label: string; icon: any; port: string; roleHint: ServerRole }[] = [
  { id: 'http', label: 'HTTP / Web', icon: Globe, port: 'TCP 80/443', roleHint: 'web' },
  { id: 'dns', label: 'DNS Server', icon: Search, port: 'UDP 53', roleHint: 'dns' },
  { id: 'dhcp', label: 'DHCP Server', icon: Wifi, port: 'UDP 67', roleHint: 'dhcp' },
  { id: 'syslog', label: 'Syslog Server', icon: FileText, port: 'UDP 514', roleHint: 'syslog' },
  { id: 'ntp', label: 'NTP Vaqt', icon: Clock, port: 'UDP 123', roleHint: 'ntp' },
  { id: 'tftp', label: 'TFTP Ombor', icon: HardDrive, port: 'UDP 69', roleHint: 'tftp' },
  { id: 'aaa', label: 'AAA / RADIUS', icon: Shield, port: 'UDP 1812', roleHint: 'aaa' },
  { id: 'mail', label: 'Email Pochta', icon: Mail, port: 'TCP 25/110', roleHint: 'mail' },
]

export function ServicesPane({ name }: { name: string }) {
  const d = useStore((s) => s.project.devices[name])

  if (!d) return null

  const cfg = d.config || {}
  const [services, setServices] = useState<ServerServicesConfig>(() => {
    return cfg.services ? JSON.parse(JSON.stringify(cfg.services)) : {}
  })
  const [role, setRole] = useState<ServerRole>((cfg.role as ServerRole) || 'multi')
  const [activeTab, setActiveTab] = useState<ServiceTab>('http')
  const [saving, setSaving] = useState(false)

  // Keep synced if device changes
  useEffect(() => {
    if (d.config?.services) {
      setServices(JSON.parse(JSON.stringify(d.config.services)))
    }
    if (d.config?.role) {
      setRole(d.config.role as ServerRole)
    }
  }, [d.config?.services, d.config?.role])

  const handleApplyPreset = async (newRole: ServerRole) => {
    setRole(newRole)
    await setServerPreset(name, newRole)
    const updated = useStore.getState().project.devices[name]?.config?.services
    if (updated) {
      setServices(JSON.parse(JSON.stringify(updated)))
    }
    // Switch to corresponding tab
    if (newRole === 'web') setActiveTab('http')
    else if (newRole === 'dns') setActiveTab('dns')
    else if (newRole === 'dhcp') setActiveTab('dhcp')
    else if (newRole === 'syslog') setActiveTab('syslog')
    else if (newRole === 'ntp') setActiveTab('ntp')
    else if (newRole === 'tftp') setActiveTab('tftp')
    else if (newRole === 'aaa') setActiveTab('aaa')
    else if (newRole === 'mail') setActiveTab('mail')
  }

  const handleSave = async () => {
    setSaving(true)
    try {
      const nextCfg: Record<string, any> = { ...cfg, role, services }
      if (services.dhcp?.pools) {
        nextCfg.dhcp_server = { pools: services.dhcp.pools }
      }
      await saveDeviceConfig(name, nextCfg)
      toast(`${name}: Xizmatlar sozlamalari saqlandi`, 'ok')
    } catch (e: unknown) {
      toast(`Xato: ${formatApiError(e)}`, 'error')
    } finally {
      setSaving(false)
    }
  }

  const updateService = <K extends keyof ServerServicesConfig>(
    key: K,
    updater: (curr: NonNullable<ServerServicesConfig[K]>) => NonNullable<ServerServicesConfig[K]>
  ) => {
    setServices((prev) => {
      const curr = prev[key] || ({} as any)
      const next = updater(curr)
      return { ...prev, [key]: next }
    })
  }

  return (
    <div className="flex h-full flex-col bg-background text-foreground text-xs overflow-hidden">
      {/* 1. Header: Role Preset Selector Bar */}
      <div className="shrink-0 border-b border-border/60 bg-muted/20 p-3 space-y-2.5">
        <div className="flex flex-wrap items-center justify-between gap-2">
          <div className="flex items-center gap-2">
            <span className="flex h-7 w-7 items-center justify-center rounded-lg bg-primary/10 text-primary">
              <Server className="h-4 w-4" />
            </span>
            <div>
              <div className="flex items-center gap-2">
                <span className="font-semibold text-sm">{name}</span>
                <Badge variant="outline" className="border-primary/40 text-primary font-mono text-[11px] px-1.5 py-0.5">
                  {serverRoleLabel(role)}
                </Badge>
              </div>
              <p className="text-[11px] text-muted-foreground">Universal Multi-Service & Server Roles Engine</p>
            </div>
          </div>
          <div className="flex items-center gap-2">
            <Button size="sm" variant="outline" onClick={handleSave} disabled={saving} className="h-7 text-xs">
              {saving ? <RefreshCw className="mr-1.5 h-3.5 w-3.5 animate-spin" /> : null}
              Saqlash (Save)
            </Button>
          </div>
        </div>

        {/* Role Presets Pills */}
        <div className="flex items-center gap-1 overflow-x-auto pb-1 scrollbar-none">
          <span className="text-[10.5px] font-semibold text-muted-foreground mr-1 shrink-0">Rollik profil:</span>
          {SERVER_ROLE_PRESETS.map((p) => {
            const isActive = role === p.key
            return (
              <button
                key={p.key}
                onClick={() => handleApplyPreset(p.key)}
                className={cn(
                  'inline-flex items-center gap-1.5 rounded-md px-2.5 py-1 text-[11px] font-medium transition-all shrink-0 border',
                  isActive
                    ? 'border-primary bg-primary text-primary-foreground shadow-sm'
                    : 'border-border/60 bg-background/60 text-muted-foreground hover:bg-accent hover:text-foreground'
                )}
                title={p.desc}
              >
                <span>{p.icon}</span>
                <span>{p.label.split('(')[0].trim()}</span>
              </button>
            )
          })}
        </div>
      </div>

      {/* 2. Main content: Left service tabs + Right configuration workspace */}
      <div className="flex flex-1 min-h-0 overflow-hidden">
        {/* Service Sidebar Tabs */}
        <div className="w-48 shrink-0 border-r border-border/60 bg-muted/10 p-2 flex flex-col gap-1 overflow-y-auto">
          <span className="px-2 py-1 text-[10px] font-semibold uppercase tracking-wider text-muted-foreground">
            Xizmatlar (Services)
          </span>
          {SERVICE_TABS.map((tab) => {
            const Icon = tab.icon
            const isTabActive = activeTab === tab.id
            const isServiceEnabled = !!(services as any)[tab.id]?.enabled

            return (
              <button
                key={tab.id}
                onClick={() => setActiveTab(tab.id)}
                className={cn(
                  'flex items-center justify-between rounded-lg px-2.5 py-2 text-left transition-colors',
                  isTabActive
                    ? 'bg-accent text-foreground font-semibold shadow-sm'
                    : 'text-muted-foreground hover:bg-accent/50 hover:text-foreground'
                )}
              >
                <div className="flex items-center gap-2 min-w-0">
                  <Icon className={cn('h-4 w-4 shrink-0', isServiceEnabled ? 'text-emerald-400' : 'text-muted-foreground')} />
                  <span className="truncate text-xs">{tab.label}</span>
                </div>
                <span
                  className={cn(
                    'h-2 w-2 rounded-full shrink-0',
                    isServiceEnabled ? 'bg-emerald-400 shadow-[0_0_6px_#34d399]' : 'bg-muted-foreground/30'
                  )}
                  title={isServiceEnabled ? 'Faol (Active)' : 'O\'chirilgan (Disabled)'}
                />
              </button>
            )
          })}
        </div>

        {/* Workspace Pane */}
        <div className="flex-1 overflow-y-auto p-4 space-y-4">
          {activeTab === 'http' && (
            <HttpServiceSection
              name={name}
              cfg={services.http || { enabled: false, port: 80, files: {} }}
              onChange={(next) => updateService('http', () => next)}
            />
          )}
          {activeTab === 'dns' && (
            <DnsServiceSection
              name={name}
              cfg={services.dns || { enabled: false, port: 53, records: [] }}
              onChange={(next) => updateService('dns', () => next)}
            />
          )}
          {activeTab === 'dhcp' && (
            <DhcpServiceSection
              cfg={services.dhcp || { enabled: false, pools: [] }}
              onChange={(next) => updateService('dhcp', () => next)}
            />
          )}
          {activeTab === 'syslog' && (
            <SyslogServiceSection
              name={name}
              cfg={services.syslog || { enabled: false, port: 514, events: [] }}
              onChange={(next) => updateService('syslog', () => next)}
            />
          )}
          {activeTab === 'ntp' && (
            <NtpServiceSection
              cfg={services.ntp || { enabled: false, port: 123, stratum: 1 }}
              onChange={(next) => updateService('ntp', () => next)}
            />
          )}
          {activeTab === 'tftp' && (
            <TftpServiceSection
              name={name}
              cfg={services.tftp || { enabled: false, port: 69, files: [] }}
              onChange={(next) => updateService('tftp', () => next)}
            />
          )}
          {activeTab === 'aaa' && (
            <AaaServiceSection
              name={name}
              cfg={services.aaa || { enabled: false, port: 1812, secret: 'cisco123', nas_clients: [], users: [] }}
              onChange={(next) => updateService('aaa', () => next)}
            />
          )}
          {activeTab === 'mail' && (
            <MailServiceSection
              cfg={services.mail || { enabled: false, domain: 'lab.net', users: [] }}
              onChange={(next) => updateService('mail', () => next)}
            />
          )}
        </div>
      </div>
    </div>
  )
}

// =========================================================================
// 🌐 HTTP Service Section
// =========================================================================
function HttpServiceSection({
  name,
  cfg,
  onChange,
}: {
  name: string
  cfg: NonNullable<ServerServicesConfig['http']>
  onChange: (cfg: NonNullable<ServerServicesConfig['http']>) => void
}) {
  const files = cfg.files || {}
  const fileNames = Object.keys(files)
  const [selectedFile, setSelectedFile] = useState<string>(fileNames[0] || 'index.html')
  const [fileContent, setFileContent] = useState<string>(files[selectedFile] || '')
  const [newFileName, setNewFileName] = useState('')
  const [showAddFile, setShowAddFile] = useState(false)

  // Web Request Tester state
  const [testUrl, setTestUrl] = useState('/')
  const [testMethod, setTestMethod] = useState<'GET' | 'POST'>('GET')
  const [testResp, setTestResp] = useState<{ status: number; headers: Record<string, string>; body: string } | null>(null)
  const [viewMode, setViewMode] = useState<'preview' | 'source'>('preview')
  const [testLoading, setTestLoading] = useState(false)

  useEffect(() => {
    if (files[selectedFile] !== undefined) {
      setFileContent(files[selectedFile])
    }
  }, [selectedFile, files])

  const handleSaveFile = () => {
    const nextFiles = { ...files, [selectedFile]: fileContent }
    onChange({ ...cfg, files: nextFiles })
    toast(`${selectedFile} saqlandi`, 'ok')
  }

  const handleAddFile = () => {
    const trimmed = newFileName.trim()
    if (!trimmed) return
    const nextFiles = { ...files, [trimmed]: `<!-- ${trimmed} -->\n<h1>${trimmed}</h1>\n<p>Yangi fayl yaratildi.</p>` }
    onChange({ ...cfg, files: nextFiles })
    setSelectedFile(trimmed)
    setNewFileName('')
    setShowAddFile(false)
  }

  const handleDeleteFile = (fn: string) => {
    if (Object.keys(files).length <= 1) {
      toast("Oxirgi HTML faylini o'chirib bo'lmaydi", 'warn')
      return
    }
    const nextFiles = { ...files }
    delete nextFiles[fn]
    const remaining = Object.keys(nextFiles)
    onChange({ ...cfg, files: nextFiles })
    setSelectedFile(remaining[0])
  }

  const handleSendTestRequest = async () => {
    setTestLoading(true)
    try {
      if (running()) {
        try {
          const res = await api.post(`/api/device/${name}/services/http/request`, {
            url: testUrl,
            method: testMethod,
          })
          setTestResp(res)
          return
        } catch {
          // fall back to simulated response
        }
      }
      // Simulated response
      const cleanPath = testUrl.replace(/^http:\/\/[^/]+/, '') || '/'
      const fileName = cleanPath === '/' ? 'index.html' : cleanPath.replace(/^\//, '')
      const content = files[fileName]

      if (content !== undefined) {
        setTestResp({
          status: 200,
          headers: { 'Content-Type': 'text/html; charset=utf-8', Server: 'NetLab/2.0 HTTP-Server' },
          body: content,
        })
        const newLog = {
          timestamp: new Date().toLocaleTimeString(),
          method: testMethod,
          url: testUrl,
          status: 200,
          client_ip: '10.0.1.20',
        }
        onChange({ ...cfg, logs: [newLog, ...(cfg.logs || [])].slice(0, 50) })
      } else {
        setTestResp({
          status: 404,
          headers: { 'Content-Type': 'text/html; charset=utf-8', Server: 'NetLab/2.0 HTTP-Server' },
          body: `<!DOCTYPE html><html><body style="background:#0f172a;color:#fff;font-family:sans-serif;padding:2rem;"><h1>404 Not Found</h1><p>So'ralgan fayl serverda topilmadi: <code>${cleanPath}</code></p></body></html>`,
        })
        const newLog = {
          timestamp: new Date().toLocaleTimeString(),
          method: testMethod,
          url: testUrl,
          status: 404,
          client_ip: '10.0.1.20',
        }
        onChange({ ...cfg, logs: [newLog, ...(cfg.logs || [])].slice(0, 50) })
      }
    } finally {
      setTestLoading(false)
    }
  }

  return (
    <div className="space-y-4">
      {/* Service Status & Port Banner */}
      <div className="flex flex-wrap items-center justify-between gap-3 rounded-lg border border-border/70 bg-card/60 p-3">
        <div className="flex items-center gap-3">
          <Checkbox
            label="HTTP / Web Server xizmatini yoqish"
            checked={!!cfg.enabled}
            onChange={(v) => onChange({ ...cfg, enabled: v })}
          />
        </div>
        <div className="flex items-center gap-3">
          <div className="flex items-center gap-1.5 text-xs">
            <span className="text-muted-foreground">HTTP Port:</span>
            <Input
              type="number"
              className="h-7 w-20 font-mono text-xs"
              value={cfg.port || 80}
              onChange={(e) => onChange({ ...cfg, port: Number(e.target.value) })}
            />
          </div>
          <div className="flex items-center gap-1.5 text-xs">
            <span className="text-muted-foreground">HTTPS:</span>
            <Input
              type="number"
              className="h-7 w-20 font-mono text-xs"
              value={cfg.https_port || 443}
              onChange={(e) => onChange({ ...cfg, https_port: Number(e.target.value) })}
            />
          </div>
        </div>
      </div>

      {/* HTML Files Manager */}
      <div className="rounded-lg border border-border/70 bg-card/40 p-3 space-y-3">
        <div className="flex items-center justify-between">
          <div className="flex items-center gap-2">
            <FileText className="h-4 w-4 text-sky-400" />
            <span className="font-semibold text-xs">HTML Fayllar boshqaruvi (Document Root)</span>
          </div>
          <Button size="sm" variant="ghost" className="h-7 text-xs" onClick={() => setShowAddFile(!showAddFile)}>
            <Plus className="mr-1 h-3.5 w-3.5" />
            Yangi fayl
          </Button>
        </div>

        {showAddFile && (
          <div className="flex items-center gap-2 bg-accent/30 p-2 rounded-md">
            <Input
              placeholder="fayl-nomi.html"
              className="h-7 flex-1 text-xs font-mono"
              value={newFileName}
              onChange={(e) => setNewFileName(e.target.value)}
            />
            <Button size="sm" className="h-7 text-xs" onClick={handleAddFile}>
              Qo'shish
            </Button>
            <Button size="sm" variant="ghost" className="h-7 text-xs" onClick={() => setShowAddFile(false)}>
              Bekor
            </Button>
          </div>
        )}

        {/* File tabs */}
        <div className="flex items-center gap-1 border-b border-border/50 pb-1.5 overflow-x-auto">
          {fileNames.map((fn) => (
            <div
              key={fn}
              onClick={() => setSelectedFile(fn)}
              className={cn(
                'group flex items-center gap-1.5 rounded-md px-2.5 py-1 text-xs font-mono cursor-pointer transition-colors',
                selectedFile === fn ? 'bg-primary text-primary-foreground font-semibold' : 'bg-muted/40 hover:bg-muted text-muted-foreground'
              )}
            >
              <span>{fn}</span>
              {fileNames.length > 1 && (
                <button
                  type="button"
                  onClick={(e) => {
                    e.stopPropagation()
                    handleDeleteFile(fn)
                  }}
                  className="rounded p-0.5 opacity-60 hover:opacity-100 hover:text-red-400"
                >
                  <Trash2 className="h-3 w-3" />
                </button>
              )}
            </div>
          ))}
        </div>

        {/* Code Editor */}
        <div className="space-y-2">
          <Textarea
            rows={8}
            className="font-mono text-xs leading-relaxed bg-background/80"
            value={fileContent}
            onChange={(e) => setFileContent(e.target.value)}
          />
          <div className="flex justify-end">
            <Button size="sm" onClick={handleSaveFile} className="h-7 text-xs">
              {selectedFile} faylini saqlash
            </Button>
          </div>
        </div>
      </div>

      {/* Web Request Tester */}
      <div className="rounded-lg border border-border/70 bg-card/40 p-3 space-y-3">
        <div className="flex items-center justify-between">
          <div className="flex items-center gap-2">
            <Globe className="h-4 w-4 text-emerald-400" />
            <span className="font-semibold text-xs">Web Request Tester (HTTP So'rov testi)</span>
          </div>
          <div className="flex items-center gap-1 bg-muted/60 p-0.5 rounded-md">
            <button
              onClick={() => setViewMode('preview')}
              className={cn('px-2 py-0.5 text-[11px] rounded transition-colors', viewMode === 'preview' ? 'bg-background shadow-sm font-medium' : 'text-muted-foreground')}
            >
              <Eye className="inline mr-1 h-3 w-3" />
              Sahifa
            </button>
            <button
              onClick={() => setViewMode('source')}
              className={cn('px-2 py-0.5 text-[11px] rounded transition-colors', viewMode === 'source' ? 'bg-background shadow-sm font-medium' : 'text-muted-foreground')}
            >
              <Code className="inline mr-1 h-3 w-3" />
              HTML Source
            </button>
          </div>
        </div>

        <div className="flex items-center gap-2">
          <div className="w-20 shrink-0">
            <Select
              value={testMethod}
              onChange={(v) => setTestMethod(v as any)}
              options={[
                { value: 'GET', label: 'GET' },
                { value: 'POST', label: 'POST' },
              ]}
            />
          </div>
          <Input
            placeholder="/ yoki /index.html yoki /about.html"
            className="h-8 font-mono text-xs flex-1"
            value={testUrl}
            onChange={(e) => setTestUrl(e.target.value)}
            onKeyDown={(e) => e.key === 'Enter' && handleSendTestRequest()}
          />
          <Button size="sm" onClick={handleSendTestRequest} disabled={testLoading} className="h-8 text-xs shrink-0 bg-emerald-600 hover:bg-emerald-500">
            {testLoading ? <RefreshCw className="mr-1 h-3 w-3 animate-spin" /> : <Send className="mr-1 h-3 w-3" />}
            Send {testMethod}
          </Button>
        </div>

        {testResp && (
          <div className="space-y-2 rounded-md border border-border/60 bg-background/90 p-2.5">
            <div className="flex items-center justify-between border-b border-border/40 pb-1.5 text-xs">
              <div className="flex items-center gap-2">
                <span className="text-muted-foreground">Holat:</span>
                <Badge variant={testResp.status === 200 ? 'default' : 'destructive'} className="font-mono text-[11px]">
                  HTTP {testResp.status} {testResp.status === 200 ? 'OK' : 'Not Found'}
                </Badge>
              </div>
              <span className="font-mono text-[10px] text-muted-foreground">Server: NetLab/2.0</span>
            </div>

            {viewMode === 'preview' ? (
              <div className="h-44 w-full rounded border border-border/50 bg-slate-950 overflow-hidden">
                <iframe
                  title="HTML Response View"
                  srcDoc={testResp.body}
                  className="h-full w-full border-none bg-white text-black"
                  sandbox="allow-same-origin"
                />
              </div>
            ) : (
              <pre className="h-44 w-full overflow-auto rounded bg-slate-950 p-2 font-mono text-[11px] text-slate-200">
                {testResp.body}
              </pre>
            )}
          </div>
        )}
      </div>

      {/* Live Access Log Table */}
      <div className="rounded-lg border border-border/70 bg-card/40 p-3 space-y-2">
        <div className="flex items-center justify-between">
          <span className="font-semibold text-xs">Jonli kirish jurnali (Live Access Log)</span>
          <Button size="sm" variant="ghost" className="h-6 text-[11px]" onClick={() => onChange({ ...cfg, logs: [] })}>
            Tozalash
          </Button>
        </div>
        <DataTable
          empty="So'rovlar jurnali bo'sh"
          columns={['Vaqt', 'Mijoz IP', 'Method', 'URL yo\'li', 'Status']}
          rows={(cfg.logs || []).map((l, i) => [
            l.timestamp,
            <span key={`ip-${i}`} className="font-mono">{l.client_ip}</span>,
            <Badge key={`m-${i}`} variant="secondary" className="font-mono text-[10px]">{l.method}</Badge>,
            <span key={`u-${i}`} className="font-mono">{l.url}</span>,
            <Badge key={`s-${i}`} variant={l.status === 200 ? 'default' : 'destructive'} className="font-mono text-[10px]">{l.status}</Badge>,
          ])}
        />
      </div>
    </div>
  )
}

// =========================================================================
// 🔍 DNS Service Section
// =========================================================================
function DnsServiceSection({
  name,
  cfg,
  onChange,
}: {
  name: string
  cfg: NonNullable<ServerServicesConfig['dns']>
  onChange: (cfg: NonNullable<ServerServicesConfig['dns']>) => void
}) {
  const records = cfg.records || []
  const [recName, setRecName] = useState('')
  const [recType, setRecType] = useState<'A' | 'CNAME' | 'TXT' | 'MX'>('A')
  const [recValue, setRecValue] = useState('')

  // Query tester
  const [queryDomain, setQueryDomain] = useState('web.lab')
  const [queryResult, setQueryResult] = useState<{ status: string; answers: string[] } | null>(null)

  const handleAddRecord = () => {
    if (!recName.trim() || !recValue.trim()) return
    const next = [...records, { name: recName.trim(), type: recType, value: recValue.trim() }]
    onChange({ ...cfg, records: next })
    setRecName('')
    setRecValue('')
    toast(`DNS yozuv qo'shildi: ${recName.trim()}`, 'ok')
  }

  const handleDeleteRecord = (idx: number) => {
    const next = records.filter((_, i) => i !== idx)
    onChange({ ...cfg, records: next })
  }

  const handleRunQuery = async () => {
    const d = queryDomain.trim().toLowerCase()
    if (!d) return

    if (running()) {
      try {
        const res = await api.post(`/api/device/${name}/services/dns/query`, { domain: d, qtype: 'A' })
        setQueryResult(res)
        return
      } catch {
        // fallback
      }
    }

    // Local resolution
    const match = records.find((r) => r.name.toLowerCase() === d)
    if (match) {
      setQueryResult({ status: 'NOERROR', answers: [match.value] })
      const newLog = {
        timestamp: new Date().toLocaleTimeString(),
        domain: d,
        type: match.type,
        answer: match.value,
        client_ip: '10.0.1.20',
      }
      onChange({ ...cfg, logs: [newLog, ...(cfg.logs || [])].slice(0, 50) })
    } else {
      setQueryResult({ status: 'NXDOMAIN', answers: [] })
    }
  }

  return (
    <div className="space-y-4">
      {/* Service Banner */}
      <div className="flex flex-wrap items-center justify-between gap-3 rounded-lg border border-border/70 bg-card/60 p-3">
        <Checkbox
          label="DNS Server xizmatini yoqish (Port 53)"
          checked={!!cfg.enabled}
          onChange={(v) => onChange({ ...cfg, enabled: v })}
        />
        <div className="flex items-center gap-1.5 text-xs">
          <span className="text-muted-foreground">Port:</span>
          <Input
            type="number"
            className="h-7 w-20 font-mono text-xs"
            value={cfg.port || 53}
            onChange={(e) => onChange({ ...cfg, port: Number(e.target.value) })}
          />
        </div>
      </div>

      {/* Domain Records Table */}
      <div className="rounded-lg border border-border/70 bg-card/40 p-3 space-y-3">
        <div className="flex items-center justify-between">
          <div className="flex items-center gap-2">
            <Search className="h-4 w-4 text-purple-400" />
            <span className="font-semibold text-xs">Domen yozuvlari jadvali (DNS Records)</span>
          </div>
          <Badge variant="outline" className="text-[10px] font-mono">
            {records.length} yozuv
          </Badge>
        </div>

        {/* Add Record Form */}
        <div className="flex flex-wrap items-center gap-2 bg-accent/20 p-2.5 rounded-lg border border-border/50">
          <Input
            placeholder="web.lab"
            className="h-7 w-36 font-mono text-xs"
            value={recName}
            onChange={(e) => setRecName(e.target.value)}
          />
          <Select
            value={recType}
            onChange={(v) => setRecType(v as any)}
            options={[
              { value: 'A', label: 'A (IPv4)' },
              { value: 'CNAME', label: 'CNAME (Alias)' },
              { value: 'TXT', label: 'TXT' },
              { value: 'MX', label: 'MX (Mail)' },
            ]}
          />
          <Input
            placeholder="10.0.1.10"
            className="h-7 flex-1 min-w-[140px] font-mono text-xs"
            value={recValue}
            onChange={(e) => setRecValue(e.target.value)}
          />
          <Button size="sm" onClick={handleAddRecord} className="h-7 text-xs">
            <Plus className="mr-1 h-3.5 w-3.5" />
            Qo'shish
          </Button>
        </div>

        <DataTable
          empty="Hali yozuvlar yo'q"
          columns={['Domen nomi', 'Yozuv turi', 'Manzil / Maqsad', 'Amal']}
          rows={records.map((r, i) => [
            <span key={`n-${i}`} className="font-mono font-medium">{r.name}</span>,
            <Badge key={`t-${i}`} variant="secondary" className="font-mono text-[10px]">{r.type}</Badge>,
            <span key={`v-${i}`} className="font-mono text-sky-400">{r.value}</span>,
            <Button
              key={`del-${i}`}
              size="icon"
              variant="ghost"
              className="h-6 w-6 text-red-400 hover:text-red-300"
              onClick={() => handleDeleteRecord(i)}
            >
              <Trash2 className="h-3.5 w-3.5" />
            </Button>,
          ])}
        />
      </div>

      {/* DNS Query Tester */}
      <div className="rounded-lg border border-border/70 bg-card/40 p-3 space-y-3">
        <div className="flex items-center gap-2">
          <Search className="h-4 w-4 text-emerald-400" />
          <span className="font-semibold text-xs">DNS Query Tester (Domen so'rovi)</span>
        </div>

        <div className="flex items-center gap-2">
          <Input
            placeholder="web.lab yoki router.lab"
            className="h-8 font-mono text-xs flex-1"
            value={queryDomain}
            onChange={(e) => setQueryDomain(e.target.value)}
            onKeyDown={(e) => e.key === 'Enter' && handleRunQuery()}
          />
          <Button size="sm" onClick={handleRunQuery} className="h-8 text-xs shrink-0 bg-purple-600 hover:bg-purple-500">
            <Search className="mr-1.5 h-3.5 w-3.5" />
            Resolve
          </Button>
        </div>

        {queryResult && (
          <div className="rounded-md border border-border/60 bg-background/80 p-2.5 space-y-1.5 text-xs">
            <div className="flex items-center gap-2">
              <span className="text-muted-foreground">Holat kodi:</span>
              <Badge variant={queryResult.status === 'NOERROR' ? 'default' : 'destructive'} className="font-mono text-[10px]">
                {queryResult.status}
              </Badge>
            </div>
            {queryResult.answers.length > 0 ? (
              <div className="flex items-center gap-2">
                <span className="text-muted-foreground">Aniqlangan IP:</span>
                <span className="font-mono font-semibold text-emerald-400">{queryResult.answers.join(', ')}</span>
              </div>
            ) : (
              <p className="text-muted-foreground text-[11px]">Ushbu domen uchun javob topilmadi (NXDOMAIN).</p>
            )}
          </div>
        )}
      </div>

      {/* Query Log Table */}
      <div className="rounded-lg border border-border/70 bg-card/40 p-3 space-y-2">
        <span className="font-semibold text-xs">So'rovlar jurnali (Query Log)</span>
        <DataTable
          empty="So'rovlar qayd etilmagan"
          columns={['Vaqt', 'Mijoz IP', 'Domen', 'Tur', 'Javob']}
          rows={(cfg.logs || []).map((l, i) => [
            l.timestamp,
            <span key={`c-${i}`} className="font-mono">{l.client_ip}</span>,
            <span key={`d-${i}`} className="font-mono">{l.domain}</span>,
            <Badge key={`t-${i}`} variant="secondary" className="font-mono text-[10px]">{l.type}</Badge>,
            <span key={`a-${i}`} className="font-mono text-emerald-400">{l.answer}</span>,
          ])}
        />
      </div>
    </div>
  )
}

// =========================================================================
// 📡 DHCP Service Section
// =========================================================================
function DhcpServiceSection({
  cfg,
  onChange,
}: {
  cfg: NonNullable<ServerServicesConfig['dhcp']>
  onChange: (cfg: NonNullable<ServerServicesConfig['dhcp']>) => void
}) {
  const pools = cfg.pools || []
  const leases = cfg.leases || []

  const [iface, setIface] = useState('')
  const [gateway, setGateway] = useState('10.0.1.1')
  const [dns, setDns] = useState('10.0.1.10')
  const [startIp, setStartIp] = useState('10.0.1.100')
  const [endIp, setEndIp] = useState('10.0.1.200')
  const [mask, setMask] = useState('255.255.255.0')
  const [leaseTime, setLeaseTime] = useState('3600')

  const handleAddPool = () => {
    const nextPool: DhcpPoolConfig = {
      iface: iface.trim(),
      gateway: gateway.trim(),
      dns: dns.trim(),
      start: startIp.trim(),
      end: endIp.trim(),
      mask: mask.trim(),
      lease: Number(leaseTime) || 3600,
    }
    onChange({ ...cfg, pools: [...pools, nextPool] })
    toast("DHCP IP hovuzi qo'shildi", 'ok')
  }

  const handleDeletePool = (idx: number) => {
    onChange({ ...cfg, pools: pools.filter((_, i) => i !== idx) })
  }

  return (
    <div className="space-y-4">
      {/* Banner */}
      <div className="rounded-lg border border-border/70 bg-card/60 p-3">
        <Checkbox
          label="DHCP Server xizmatini yoqish (Dinamik IP taqsimlash)"
          checked={!!cfg.enabled}
          onChange={(v) => onChange({ ...cfg, enabled: v })}
        />
      </div>

      {/* Pools Table */}
      <div className="rounded-lg border border-border/70 bg-card/40 p-3 space-y-3">
        <div className="flex items-center justify-between">
          <div className="flex items-center gap-2">
            <Wifi className="h-4 w-4 text-emerald-400" />
            <span className="font-semibold text-xs">DHCP IP Manzillar Hovuzlari (Pools)</span>
          </div>
          <Badge variant="outline" className="font-mono text-[10px]">
            {pools.length} ta hovuz
          </Badge>
        </div>

        {/* Add Pool Form */}
        <div className="grid grid-cols-2 md:grid-cols-4 gap-2 bg-accent/20 p-2.5 rounded-lg border border-border/50 text-xs">
          <Field label="Interfeys (ixtiyoriy)">
            <Input placeholder="srv1-eth1" value={iface} onChange={(e) => setIface(e.target.value)} />
          </Field>
          <Field label="Default Gateway">
            <Input placeholder="10.0.1.1" value={gateway} onChange={(e) => setGateway(e.target.value)} />
          </Field>
          <Field label="DNS Server">
            <Input placeholder="10.0.1.10" value={dns} onChange={(e) => setDns(e.target.value)} />
          </Field>
          <Field label="Subnet Mask">
            <Input placeholder="255.255.255.0" value={mask} onChange={(e) => setMask(e.target.value)} />
          </Field>
          <Field label="Boshlang'ich IP (Start)">
            <Input placeholder="10.0.1.100" value={startIp} onChange={(e) => setStartIp(e.target.value)} />
          </Field>
          <Field label="Oxirgi IP (End)">
            <Input placeholder="10.0.1.200" value={endIp} onChange={(e) => setEndIp(e.target.value)} />
          </Field>
          <Field label="Lizing (soniya)">
            <Input placeholder="3600" value={leaseTime} onChange={(e) => setLeaseTime(e.target.value)} />
          </Field>
          <div className="flex items-end">
            <Button size="sm" onClick={handleAddPool} className="h-8 w-full text-xs">
              <Plus className="mr-1 h-3.5 w-3.5" />
              Hovuz qo'shish
            </Button>
          </div>
        </div>

        <DataTable
          empty="DHCP hovuzi mavjud emas"
          columns={['Interfeys', 'Default Gateway', 'DNS Server', 'IP diapazoni', 'Mask', 'Lizing', 'Amal']}
          rows={pools.map((p, i) => [
            p.iface || 'Barchasi (*)',
            <span key={`gw-${i}`} className="font-mono">{p.gateway}</span>,
            <span key={`dns-${i}`} className="font-mono">{p.dns || '—'}</span>,
            <span key={`rng-${i}`} className="font-mono text-emerald-400">{p.start} – {p.end}</span>,
            <span key={`m-${i}`} className="font-mono text-muted-foreground">{p.mask}</span>,
            `${p.lease || 3600}s`,
            <Button
              key={`del-${i}`}
              size="icon"
              variant="ghost"
              className="h-6 w-6 text-red-400"
              onClick={() => handleDeletePool(i)}
            >
              <Trash2 className="h-3.5 w-3.5" />
            </Button>,
          ])}
        />
      </div>

      {/* Leases Table */}
      <div className="rounded-lg border border-border/70 bg-card/40 p-3 space-y-2">
        <span className="font-semibold text-xs">Faol DHCP Lizinglar (Active Leases)</span>
        <DataTable
          empty="Hozirda berilgan lizinglar yo'q"
          columns={['MAC manzil', 'Berilgan IP', 'Xost nomi', 'Muddati']}
          rows={leases.map((l, i) => [
            <span key={`m-${i}`} className="font-mono">{l.mac}</span>,
            <span key={`ip-${i}`} className="font-mono font-semibold text-emerald-400">{l.ip}</span>,
            <span key={`h-${i}`} className="font-mono text-sky-400">{l.hostname || '—'}</span>,
            l.expires || '59 min',
          ])}
        />
      </div>
    </div>
  )
}

// =========================================================================
// 📋 Syslog Service Section
// =========================================================================
const SEV_BADGES: Record<number, { label: string; className: string }> = {
  0: { label: 'EMERGENCY', className: 'bg-red-950 text-red-300 border-red-800' },
  1: { label: 'ALERT', className: 'bg-red-900 text-red-200 border-red-700' },
  2: { label: 'CRITICAL', className: 'bg-red-700 text-white border-red-600' },
  3: { label: 'ERROR', className: 'bg-rose-600 text-white border-rose-500' },
  4: { label: 'WARNING', className: 'bg-amber-600 text-white border-amber-500' },
  5: { label: 'NOTICE', className: 'bg-blue-600 text-white border-blue-500' },
  6: { label: 'INFO', className: 'bg-sky-600 text-white border-sky-500' },
  7: { label: 'DEBUG', className: 'bg-slate-700 text-slate-300 border-slate-600' },
}

function SyslogServiceSection({
  name,
  cfg,
  onChange,
}: {
  name: string
  cfg: NonNullable<ServerServicesConfig['syslog']>
  onChange: (cfg: NonNullable<ServerServicesConfig['syslog']>) => void
}) {
  const events = cfg.events || []
  const [filterText, setFilterText] = useState('')
  const [filterSev, setFilterSev] = useState<string>('all')

  // Test syslog sender
  const [testSrc, setTestSrc] = useState('r1')
  const [testSev, setTestSev] = useState('5')
  const [testMsg, setTestMsg] = useState('%SYS-5-CONFIG_I: Configured from console by admin')

  const filtered = useMemo(() => {
    return events.filter((ev) => {
      if (filterSev !== 'all' && ev.severity !== Number(filterSev)) return false
      if (filterText) {
        const q = filterText.toLowerCase()
        return (
          ev.message.toLowerCase().includes(q) ||
          ev.source.toLowerCase().includes(q) ||
          ev.timestamp.toLowerCase().includes(q)
        )
      }
      return true
    })
  }, [events, filterSev, filterText])

  const handleSendTestSyslog = async () => {
    const sev = Number(testSev)
    const newEvent: SyslogEvent = {
      timestamp: new Date().toLocaleTimeString(),
      severity: sev,
      source: testSrc.trim() || 'r1',
      message: testMsg.trim(),
    }

    if (running()) {
      try {
        await api.post(`/api/device/${name}/services/syslog/send`, newEvent)
      } catch {
        // fallback
      }
    }

    onChange({ ...cfg, events: [newEvent, ...events] })
    toast("Syslog hodisasi qo'shildi", 'ok')
  }

  return (
    <div className="space-y-4">
      {/* Banner */}
      <div className="flex flex-wrap items-center justify-between gap-3 rounded-lg border border-border/70 bg-card/60 p-3">
        <Checkbox
          label="Syslog Markaziy Jurnal xizmati (Port 514 UDP)"
          checked={!!cfg.enabled}
          onChange={(v) => onChange({ ...cfg, enabled: v })}
        />
        <div className="flex items-center gap-1.5 text-xs">
          <span className="text-muted-foreground">Port:</span>
          <Input
            type="number"
            className="h-7 w-20 font-mono text-xs"
            value={cfg.port || 514}
            onChange={(e) => onChange({ ...cfg, port: Number(e.target.value) })}
          />
        </div>
      </div>

      {/* Test Log Generator */}
      <div className="rounded-lg border border-border/70 bg-card/40 p-3 space-y-2">
        <span className="font-semibold text-xs">Syslog hodisasi yuborish (Test Injection)</span>
        <div className="flex flex-wrap items-center gap-2">
          <Input
            placeholder="r1"
            className="h-7 w-24 font-mono text-xs"
            value={testSrc}
            onChange={(e) => setTestSrc(e.target.value)}
          />
          <Select
            value={testSev}
            onChange={(v) => setTestSev(v)}
            options={[
              { value: '0', label: '0 - Emergency' },
              { value: '1', label: '1 - Alert' },
              { value: '2', label: '2 - Critical' },
              { value: '3', label: '3 - Error' },
              { value: '4', label: '4 - Warning' },
              { value: '5', label: '5 - Notice' },
              { value: '6', label: '6 - Info' },
              { value: '7', label: '7 - Debug' },
            ]}
          />
          <Input
            placeholder="Xabar matni..."
            className="h-7 flex-1 min-w-[200px] font-mono text-xs"
            value={testMsg}
            onChange={(e) => setTestMsg(e.target.value)}
          />
          <Button size="sm" onClick={handleSendTestSyslog} className="h-7 text-xs bg-amber-600 hover:bg-amber-500">
            <Send className="mr-1 h-3 w-3" />
            Yuborish
          </Button>
        </div>
      </div>

      {/* Events Table & Filter */}
      <div className="rounded-lg border border-border/70 bg-card/40 p-3 space-y-3">
        <div className="flex flex-wrap items-center justify-between gap-2">
          <div className="flex items-center gap-2">
            <FileText className="h-4 w-4 text-amber-400" />
            <span className="font-semibold text-xs">Qabul qilingan tizim jurnallari (Syslog Events)</span>
          </div>
          <Button size="sm" variant="ghost" className="h-6 text-[11px]" onClick={() => onChange({ ...cfg, events: [] })}>
            Tozalash
          </Button>
        </div>

        {/* Filter controls */}
        <div className="flex flex-wrap items-center gap-2">
          <Input
            placeholder="Qidiruv (xabar, manba)..."
            className="h-7 w-56 text-xs"
            value={filterText}
            onChange={(e) => setFilterText(e.target.value)}
          />
          <Select
            value={filterSev}
            onChange={(v) => setFilterSev(v)}
            options={[
              { value: 'all', label: 'Barcha darajalar (0-7)' },
              { value: '0', label: '0 - Emergency' },
              { value: '1', label: '1 - Alert' },
              { value: '2', label: '2 - Critical' },
              { value: '3', label: '3 - Error' },
              { value: '4', label: '4 - Warning' },
              { value: '5', label: '5 - Notice' },
              { value: '6', label: '6 - Info' },
              { value: '7', label: '7 - Debug' },
            ]}
          />
          <span className="text-[11px] text-muted-foreground ml-auto">{filtered.length} ta yozuv</span>
        </div>

        <DataTable
          empty="Hech qanday syslog hodisalari topilmadi"
          columns={['Vaqt', 'Daraja', 'Manba', 'Hodisa xabari']}
          rows={filtered.map((ev, i) => {
            const b = SEV_BADGES[ev.severity] || SEV_BADGES[5]
            return [
              <span key={`t-${i}`} className="font-mono text-muted-foreground text-[11px]">{ev.timestamp}</span>,
              <Badge key={`s-${i}`} className={cn('font-mono text-[9.5px] px-1.5 py-0 border', b.className)}>
                {ev.severity} - {b.label}
              </Badge>,
              <span key={`src-${i}`} className="font-mono font-semibold text-foreground">{ev.source}</span>,
              <span key={`m-${i}`} className="font-mono text-[11px] text-slate-200">{ev.message}</span>,
            ]
          })}
        />
      </div>
    </div>
  )
}

// =========================================================================
// 🕒 NTP Service Section
// =========================================================================
function NtpServiceSection({
  cfg,
  onChange,
}: {
  cfg: NonNullable<ServerServicesConfig['ntp']>
  onChange: (cfg: NonNullable<ServerServicesConfig['ntp']>) => void
}) {
  const [clockTime, setClockTime] = useState<string>('')

  useEffect(() => {
    const update = () => setClockTime(new Date().toUTCString())
    update()
    const timer = setInterval(update, 1000)
    return () => clearInterval(timer)
  }, [])

  return (
    <div className="space-y-4">
      {/* Banner */}
      <div className="flex flex-wrap items-center justify-between gap-3 rounded-lg border border-border/70 bg-card/60 p-3">
        <Checkbox
          label="NTP Tarmoq Vaqti xizmatini yoqish (Port 123 UDP)"
          checked={!!cfg.enabled}
          onChange={(v) => onChange({ ...cfg, enabled: v })}
        />
        <div className="flex items-center gap-1.5 text-xs">
          <span className="text-muted-foreground">Port:</span>
          <Input
            type="number"
            className="h-7 w-20 font-mono text-xs"
            value={cfg.port || 123}
            onChange={(e) => onChange({ ...cfg, port: Number(e.target.value) })}
          />
        </div>
      </div>

      {/* Clock Dashboard Card */}
      <div className="rounded-lg border border-border/70 bg-card/40 p-4 space-y-3">
        <div className="flex items-center gap-2">
          <Clock className="h-5 w-5 text-cyan-400" />
          <span className="font-semibold text-sm">Server Vaqt Ko'rsatkichi (Master Reference Clock)</span>
        </div>

        <div className="grid grid-cols-1 md:grid-cols-3 gap-3 pt-1">
          <div className="rounded-lg border border-border/60 bg-background/80 p-3 space-y-1">
            <span className="text-[11px] text-muted-foreground">Hozirgi Server Vaqti (UTC):</span>
            <div className="font-mono text-base font-bold text-cyan-400">{clockTime}</div>
          </div>
          <div className="rounded-lg border border-border/60 bg-background/80 p-3 space-y-1">
            <span className="text-[11px] text-muted-foreground">Stratum Darajasi:</span>
            <div className="flex items-center gap-2">
              <Badge variant="default" className="bg-cyan-600 text-white font-mono text-xs">
                Stratum {cfg.stratum || 1}
              </Badge>
              <span className="text-[11px] text-muted-foreground">
                {cfg.stratum === 1 ? 'Primary Reference' : 'Secondary'}
              </span>
            </div>
          </div>
          <div className="rounded-lg border border-border/60 bg-background/80 p-3 space-y-1">
            <span className="text-[11px] text-muted-foreground">Reference Clock ID:</span>
            <div className="font-mono text-xs text-foreground font-semibold">.LOCL. (Atomic Simulator)</div>
            <div className="text-[10px] text-emerald-400">Jitter: &lt; 0.05 ms</div>
          </div>
        </div>
      </div>

      {/* Synchronized Clients List */}
      <div className="rounded-lg border border-border/70 bg-card/40 p-3 space-y-2">
        <span className="font-semibold text-xs">Sinxronlangan mijozlar (Synchronized NTP Clients)</span>
        <DataTable
          empty="Hozirda bog'langan mijozlar yo'q"
          columns={['Mijoz qurilma (IP)', 'Sinxronizatsiya holati', 'Ofset (Offset)', 'Stratum']}
          rows={(cfg.clients || ['10.0.1.1 (r1)', '10.0.1.2 (sw1)', '10.0.1.20 (pc1)']).map((c, i) => [
            <span key={`c-${i}`} className="font-mono font-medium">{c}</span>,
            <span key={`st-${i}`} className="inline-flex items-center gap-1 text-emerald-400 font-medium">
              <CheckCircle2 className="h-3.5 w-3.5" /> Synchronized
            </span>,
            '+0.012 ms',
            `Stratum ${(cfg.stratum || 1) + 1}`,
          ])}
        />
      </div>
    </div>
  )
}

// =========================================================================
// 📁 TFTP Service Section
// =========================================================================
function TftpServiceSection({
  name,
  cfg,
  onChange,
}: {
  name: string
  cfg: NonNullable<ServerServicesConfig['tftp']>
  onChange: (cfg: NonNullable<ServerServicesConfig['tftp']>) => void
}) {
  const files = cfg.files || []
  const [newFileName, setNewFileName] = useState('')
  const [newFileSize, setNewFileSize] = useState('1.5 KB')
  const [newFileType, setNewFileType] = useState('Router Config')
  const [showAdd, setShowAdd] = useState(false)

  // Test transfer state
  const [transferFile, setTransferFile] = useState(files[0]?.name || '')
  const [transferAction, setTransferAction] = useState<'get' | 'put'>('get')
  const [transferMsg, setTransferMsg] = useState<string | null>(null)
  const [transferLoading, setTransferLoading] = useState(false)

  const handleAddFile = () => {
    if (!newFileName.trim()) return
    const next: TftpFile = {
      name: newFileName.trim(),
      size: newFileSize.trim() || '1.0 KB',
      type: newFileType,
      content: `! TFTP fayl: ${newFileName.trim()}\n! Sana: ${new Date().toISOString()}\n`,
    }
    onChange({ ...cfg, files: [...files, next] })
    setNewFileName('')
    setShowAdd(false)
    toast("Fayl TFTP omboriga yuklandi", 'ok')
  }

  const handleDeleteFile = (idx: number) => {
    onChange({ ...cfg, files: files.filter((_, i) => i !== idx) })
  }

  const handleTestTransfer = async () => {
    setTransferLoading(true)
    setTransferMsg(null)
    try {
      if (running()) {
        try {
          const res = await api.post(`/api/device/${name}/services/tftp/transfer`, {
            filename: transferFile,
            action: transferAction,
          })
          setTransferMsg(`Muvaffaqiyatli: ${res.bytes || '2.4 KB'} uzatildi (${res.duration || '0.04s'})`)
          return
        } catch {
          // fallback
        }
      }
      // Simulated transfer
      const f = files.find((x) => x.name === transferFile)
      if (f) {
        setTransferMsg(`TFTP ${transferAction.toUpperCase()}: "${f.name}" (${f.size}) uzatildi. Holat: 100% OK`)
      } else {
        setTransferMsg(`Xato: TFTP serverda "${transferFile}" topilmadi (File Not Found)`)
      }
    } finally {
      setTransferLoading(false)
    }
  }

  return (
    <div className="space-y-4">
      {/* Banner */}
      <div className="flex flex-wrap items-center justify-between gap-3 rounded-lg border border-border/70 bg-card/60 p-3">
        <Checkbox
          label="TFTP / FTP Fayllar Ombori xizmati (Port 69 UDP)"
          checked={!!cfg.enabled}
          onChange={(v) => onChange({ ...cfg, enabled: v })}
        />
        <div className="flex items-center gap-1.5 text-xs">
          <span className="text-muted-foreground">Port:</span>
          <Input
            type="number"
            className="h-7 w-20 font-mono text-xs"
            value={cfg.port || 69}
            onChange={(e) => onChange({ ...cfg, port: Number(e.target.value) })}
          />
        </div>
      </div>

      {/* Files Repository */}
      <div className="rounded-lg border border-border/70 bg-card/40 p-3 space-y-3">
        <div className="flex items-center justify-between">
          <div className="flex items-center gap-2">
            <HardDrive className="h-4 w-4 text-pink-400" />
            <span className="font-semibold text-xs">Cisco IOS Obrazlar va Konfiguratsiyalar Ombori</span>
          </div>
          <Button size="sm" variant="ghost" className="h-7 text-xs" onClick={() => setShowAdd(!showAdd)}>
            <Plus className="mr-1 h-3.5 w-3.5" />
            Fayl yuklash
          </Button>
        </div>

        {showAdd && (
          <div className="flex flex-wrap items-center gap-2 bg-accent/20 p-2.5 rounded-lg border border-border/50">
            <Input
              placeholder="router-config.cfg yoki ios.bin"
              className="h-7 w-56 font-mono text-xs"
              value={newFileName}
              onChange={(e) => setNewFileName(e.target.value)}
            />
            <Input
              placeholder="2.4 KB"
              className="h-7 w-24 text-xs"
              value={newFileSize}
              onChange={(e) => setNewFileSize(e.target.value)}
            />
            <Select
              value={newFileType}
              onChange={(v) => setNewFileType(v)}
              options={[
                { value: 'Cisco IOS Image', label: 'Cisco IOS Image (.bin)' },
                { value: 'Router Config', label: 'Router Config (.cfg)' },
                { value: 'Text File', label: 'Text File (.txt)' },
              ]}
            />
            <Button size="sm" onClick={handleAddFile} className="h-7 text-xs">
              Yuklash
            </Button>
            <Button size="sm" variant="ghost" className="h-7 text-xs" onClick={() => setShowAdd(false)}>
              Bekor
            </Button>
          </div>
        )}

        <DataTable
          empty="Ombor bo'sh"
          columns={['Fayl nomi', 'Hajmi', 'Fayl turi', 'Amallar']}
          rows={files.map((f, i) => [
            <span key={`fn-${i}`} className="font-mono font-medium text-foreground">{f.name}</span>,
            <span key={`sz-${i}`} className="font-mono text-muted-foreground">{f.size}</span>,
            <Badge key={`tp-${i}`} variant="secondary" className="text-[10px]">{f.type}</Badge>,
            <div key={`act-${i}`} className="flex items-center gap-1">
              <Button
                size="sm"
                variant="ghost"
                className="h-6 text-[11px] text-pink-400"
                onClick={() => {
                  setTransferFile(f.name)
                  handleTestTransfer()
                }}
              >
                <Download className="mr-1 h-3 w-3" /> Yuklab olish
              </Button>
              <Button
                size="icon"
                variant="ghost"
                className="h-6 w-6 text-red-400"
                onClick={() => handleDeleteFile(i)}
              >
                <Trash2 className="h-3.5 w-3.5" />
              </Button>
            </div>,
          ])}
        />
      </div>

      {/* TFTP Transfer Tester */}
      <div className="rounded-lg border border-border/70 bg-card/40 p-3 space-y-3">
        <div className="flex items-center gap-2">
          <Download className="h-4 w-4 text-emerald-400" />
          <span className="font-semibold text-xs">TFTP Transfer Tester (Yuklash testi)</span>
        </div>

        <div className="flex items-center gap-2">
          <div className="w-44 shrink-0">
            <Select
              value={transferAction}
              onChange={(v) => setTransferAction(v as any)}
              options={[
                { value: 'get', label: 'TFTP GET (Download)' },
                { value: 'put', label: 'TFTP PUT (Upload)' },
              ]}
            />
          </div>
          <Input
            placeholder="fayl-nomi.cfg"
            className="h-8 font-mono text-xs flex-1"
            value={transferFile}
            onChange={(e) => setTransferFile(e.target.value)}
          />
          <Button size="sm" onClick={handleTestTransfer} disabled={transferLoading} className="h-8 text-xs shrink-0 bg-pink-600 hover:bg-pink-500">
            {transferLoading ? <RefreshCw className="mr-1.5 h-3.5 w-3.5 animate-spin" /> : <Download className="mr-1.5 h-3.5 w-3.5" />}
            Test Transfer
          </Button>
        </div>

        {transferMsg && (
          <div className="rounded bg-background/80 p-2 font-mono text-xs border border-border/50 text-emerald-400">
            {transferMsg}
          </div>
        )}
      </div>
    </div>
  )
}

// =========================================================================
// 🔐 AAA / RADIUS Service Section
// =========================================================================
function AaaServiceSection({
  name,
  cfg,
  onChange,
}: {
  name: string
  cfg: NonNullable<ServerServicesConfig['aaa']>
  onChange: (cfg: NonNullable<ServerServicesConfig['aaa']>) => void
}) {
  const nasClients = cfg.nas_clients || []
  const users = cfg.users || []

  // Add user form
  const [username, setUsername] = useState('')
  const [password, setPassword] = useState('')
  const [privilege, setPrivilege] = useState('15')

  // Add NAS client form
  const [nasIp, setNasIp] = useState('')
  const [nasSecret, setNasSecret] = useState(cfg.secret || 'cisco123')

  // Auth tester
  const [testUser, setTestUser] = useState('admin')
  const [testPass, setTestPass] = useState('Cisco123!')
  const [authResult, setAuthResult] = useState<string | null>(null)

  const handleAddUser = () => {
    if (!username.trim() || !password.trim()) return
    const nextUser: AaaUser = {
      username: username.trim(),
      password: password.trim(),
      privilege: Number(privilege) || 1,
    }
    onChange({ ...cfg, users: [...users, nextUser] })
    setUsername('')
    setPassword('')
    toast(`AAA foydalanuvchi qo'shildi: ${nextUser.username}`, 'ok')
  }

  const handleAddNas = () => {
    if (!nasIp.trim()) return
    const nextNas: AaaNasClient = {
      ip: nasIp.trim(),
      secret: nasSecret.trim() || 'cisco123',
    }
    onChange({ ...cfg, nas_clients: [...nasClients, nextNas] })
    setNasIp('')
    toast(`NAS client qo'shildi: ${nextNas.ip}`, 'ok')
  }

  const handleTestAuth = async () => {
    if (running()) {
      try {
        const res = await api.post(`/api/device/${name}/services/aaa/auth`, {
          username: testUser,
          password: testPass,
        })
        setAuthResult(res.authenticated ? `Access-Accept (Privilege ${res.privilege || 15})` : 'Access-Reject: Invalid Credentials')
        return
      } catch {
        // fallback
      }
    }
    // Simulated check
    const matched = users.find((u) => u.username === testUser && u.password === testPass)
    if (matched) {
      setAuthResult(`Access-Accept (Privilege Level: ${matched.privilege})`)
    } else {
      setAuthResult('Access-Reject: Foydalanuvchi nomi yoki parol noto\'g\'ri!')
    }
  }

  return (
    <div className="space-y-4">
      {/* Banner */}
      <div className="flex flex-wrap items-center justify-between gap-3 rounded-lg border border-border/70 bg-card/60 p-3">
        <Checkbox
          label="AAA / RADIUS Autentifikatsiya xizmati (Port 1812 UDP)"
          checked={!!cfg.enabled}
          onChange={(v) => onChange({ ...cfg, enabled: v })}
        />
        <div className="flex items-center gap-3">
          <div className="flex items-center gap-1.5 text-xs">
            <span className="text-muted-foreground">Port:</span>
            <Input
              type="number"
              className="h-7 w-20 font-mono text-xs"
              value={cfg.port || 1812}
              onChange={(e) => onChange({ ...cfg, port: Number(e.target.value) })}
            />
          </div>
          <div className="flex items-center gap-1.5 text-xs">
            <span className="text-muted-foreground">Secret:</span>
            <Input
              className="h-7 w-28 font-mono text-xs"
              value={cfg.secret || 'cisco123'}
              onChange={(e) => onChange({ ...cfg, secret: e.target.value })}
            />
          </div>
        </div>
      </div>

      {/* User Accounts Table */}
      <div className="rounded-lg border border-border/70 bg-card/40 p-3 space-y-3">
        <div className="flex items-center justify-between">
          <div className="flex items-center gap-2">
            <User className="h-4 w-4 text-red-400" />
            <span className="font-semibold text-xs">Foydalanuvchi hisoblari (User Accounts)</span>
          </div>
          <Badge variant="outline" className="font-mono text-[10px]">
            {users.length} hisob
          </Badge>
        </div>

        {/* Add User Form */}
        <div className="flex flex-wrap items-center gap-2 bg-accent/20 p-2.5 rounded-lg border border-border/50">
          <Input
            placeholder="Username"
            className="h-7 w-32 font-mono text-xs"
            value={username}
            onChange={(e) => setUsername(e.target.value)}
          />
          <Input
            type="password"
            placeholder="Parol"
            className="h-7 w-32 font-mono text-xs"
            value={password}
            onChange={(e) => setPassword(e.target.value)}
          />
          <Select
            value={privilege}
            onChange={(v) => setPrivilege(v)}
            options={[
              { value: '15', label: 'Privilege 15 (Admin / Full Exec)' },
              { value: '7', label: 'Privilege 7 (Operator)' },
              { value: '1', label: 'Privilege 1 (User / Read-Only)' },
            ]}
          />
          <Button size="sm" onClick={handleAddUser} className="h-7 text-xs">
            <Plus className="mr-1 h-3.5 w-3.5" />
            Qo'shish
          </Button>
        </div>

        <DataTable
          empty="Foydalanuvchilar mavjud emas"
          columns={['Foydalanuvchi', 'Parol', 'Privilege', 'Amal']}
          rows={users.map((u, i) => [
            <span key={`u-${i}`} className="font-mono font-semibold">{u.username}</span>,
            '••••••••',
            <Badge key={`p-${i}`} variant={u.privilege >= 15 ? 'default' : 'secondary'} className="font-mono text-[10px]">
              Privilege {u.privilege}
            </Badge>,
            <Button
              key={`del-${i}`}
              size="icon"
              variant="ghost"
              className="h-6 w-6 text-red-400"
              onClick={() => onChange({ ...cfg, users: users.filter((_, idx) => idx !== i) })}
            >
              <Trash2 className="h-3.5 w-3.5" />
            </Button>,
          ])}
        />
      </div>

      {/* NAS Clients Table */}
      <div className="rounded-lg border border-border/70 bg-card/40 p-3 space-y-3">
        <div className="flex items-center justify-between">
          <div className="flex items-center gap-2">
            <Shield className="h-4 w-4 text-sky-400" />
            <span className="font-semibold text-xs">NAS Mijozlar (Network Access Servers / Routers)</span>
          </div>
        </div>

        <div className="flex items-center gap-2 bg-accent/20 p-2 rounded-lg border border-border/50">
          <Input
            placeholder="Router IP (masalan: 10.0.1.1)"
            className="h-7 flex-1 font-mono text-xs"
            value={nasIp}
            onChange={(e) => setNasIp(e.target.value)}
          />
          <Input
            placeholder="Secret (cisco123)"
            className="h-7 w-36 font-mono text-xs"
            value={nasSecret}
            onChange={(e) => setNasSecret(e.target.value)}
          />
          <Button size="sm" onClick={handleAddNas} className="h-7 text-xs">
            <Plus className="mr-1 h-3.5 w-3.5" /> NAS Qo'shish
          </Button>
        </div>

        <DataTable
          empty="NAS mijozlar yo'q"
          columns={['NAS IP manzili', 'Maxfiy kalit (Secret)', 'Amal']}
          rows={nasClients.map((nas, i) => [
            <span key={`nip-${i}`} className="font-mono font-medium">{nas.ip}</span>,
            <span key={`nsec-${i}`} className="font-mono text-muted-foreground">{nas.secret}</span>,
            <Button
              key={`ndel-${i}`}
              size="icon"
              variant="ghost"
              className="h-6 w-6 text-red-400"
              onClick={() => onChange({ ...cfg, nas_clients: nasClients.filter((_, idx) => idx !== i) })}
            >
              <Trash2 className="h-3.5 w-3.5" />
            </Button>,
          ])}
        />
      </div>

      {/* RADIUS Auth Tester */}
      <div className="rounded-lg border border-border/70 bg-card/40 p-3 space-y-3">
        <div className="flex items-center gap-2">
          <Key className="h-4 w-4 text-emerald-400" />
          <span className="font-semibold text-xs">RADIUS Autentifikatsiya Testi</span>
        </div>
        <div className="flex items-center gap-2">
          <Input
            placeholder="Username (admin)"
            className="h-8 font-mono text-xs w-36"
            value={testUser}
            onChange={(e) => setTestUser(e.target.value)}
          />
          <Input
            type="password"
            placeholder="Password"
            className="h-8 font-mono text-xs w-36"
            value={testPass}
            onChange={(e) => setTestPass(e.target.value)}
          />
          <Button size="sm" onClick={handleTestAuth} className="h-8 text-xs bg-red-600 hover:bg-red-500">
            <Lock className="mr-1.5 h-3.5 w-3.5" /> Authenticate
          </Button>
        </div>

        {authResult && (
          <div
            className={cn(
              'rounded p-2 text-xs font-mono border',
              authResult.startsWith('Access-Accept')
                ? 'bg-emerald-950/40 border-emerald-700 text-emerald-300'
                : 'bg-red-950/40 border-red-700 text-red-300'
            )}
          >
            {authResult}
          </div>
        )}
      </div>
    </div>
  )
}

// =========================================================================
// ✉️ Email Service Section
// =========================================================================
function MailServiceSection({
  cfg,
  onChange,
}: {
  cfg: NonNullable<ServerServicesConfig['mail']>
  onChange: (cfg: NonNullable<ServerServicesConfig['mail']>) => void
}) {
  const users = cfg.users || []
  const inbox = cfg.inbox || []

  const [newUser, setNewUser] = useState('')
  const [selectedMail, setSelectedMail] = useState<any>(inbox[0] || null)

  const handleAddUser = () => {
    if (!newUser.trim()) return
    const formatted = newUser.includes('@') ? newUser.trim() : `${newUser.trim()}@${cfg.domain || 'lab.net'}`
    onChange({ ...cfg, users: [...users, formatted] })
    setNewUser('')
  }

  return (
    <div className="space-y-4">
      {/* Banner */}
      <div className="flex flex-wrap items-center justify-between gap-3 rounded-lg border border-border/70 bg-card/60 p-3">
        <Checkbox
          label="Korporativ Elektron Pochta xizmati (SMTP 25, POP3 110)"
          checked={!!cfg.enabled}
          onChange={(v) => onChange({ ...cfg, enabled: v })}
        />
        <div className="flex items-center gap-1.5 text-xs">
          <span className="text-muted-foreground">Domen:</span>
          <Input
            className="h-7 w-32 font-mono text-xs"
            value={cfg.domain || 'lab.net'}
            onChange={(e) => onChange({ ...cfg, domain: e.target.value })}
          />
        </div>
      </div>

      {/* Users List */}
      <div className="rounded-lg border border-border/70 bg-card/40 p-3 space-y-3">
        <span className="font-semibold text-xs">Pochta hisoblari (Mailboxes)</span>
        <div className="flex items-center gap-2">
          <Input
            placeholder="user1 yoki user1@lab.net"
            className="h-7 flex-1 font-mono text-xs"
            value={newUser}
            onChange={(e) => setNewUser(e.target.value)}
          />
          <Button size="sm" onClick={handleAddUser} className="h-7 text-xs">
            <Plus className="mr-1 h-3.5 w-3.5" /> Akkaunt ochish
          </Button>
        </div>
        <div className="flex flex-wrap gap-1.5 pt-1">
          {users.map((u, i) => (
            <Badge key={i} variant="secondary" className="font-mono text-[11px] px-2 py-1">
              <Mail className="mr-1.5 h-3 w-3" />
              {u}
            </Badge>
          ))}
        </div>
      </div>

      {/* Inbox Simulation */}
      <div className="rounded-lg border border-border/70 bg-card/40 p-3 space-y-3">
        <span className="font-semibold text-xs">Simulyatsiya qilingan kiruvchi xatlar (Inbox)</span>
        <div className="grid grid-cols-1 md:grid-cols-2 gap-3">
          <div className="space-y-1 rounded border border-border/50 bg-background/60 p-2 max-h-48 overflow-y-auto">
            {inbox.map((m) => (
              <div
                key={m.id}
                onClick={() => setSelectedMail(m)}
                className={cn(
                  'p-2 rounded cursor-pointer transition-colors text-xs border border-transparent',
                  selectedMail?.id === m.id ? 'bg-primary/10 border-primary/40 font-medium' : 'hover:bg-accent/40'
                )}
              >
                <div className="flex items-center justify-between text-[11px]">
                  <span className="font-semibold text-foreground truncate">{m.from}</span>
                  <span className="text-muted-foreground text-[10px]">{m.date}</span>
                </div>
                <div className="truncate text-foreground/90">{m.subject}</div>
              </div>
            ))}
          </div>

          <div className="rounded border border-border/50 bg-background/90 p-3 text-xs space-y-2">
            {selectedMail ? (
              <>
                <div className="border-b border-border/40 pb-1.5 space-y-0.5">
                  <div className="font-semibold text-sm">{selectedMail.subject}</div>
                  <div className="text-[11px] text-muted-foreground">
                    Kimdan: <span className="font-mono text-foreground">{selectedMail.from}</span> → Kimga: <span className="font-mono text-foreground">{selectedMail.to}</span>
                  </div>
                </div>
                <p className="text-xs text-foreground/90 leading-relaxed whitespace-pre-wrap">{selectedMail.body}</p>
              </>
            ) : (
              <div className="text-muted-foreground text-center py-8">O'qish uchun xatni tanlang</div>
            )}
          </div>
        </div>
      </div>
    </div>
  )
}
