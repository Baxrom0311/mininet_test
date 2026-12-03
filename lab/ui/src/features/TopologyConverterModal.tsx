import { useEffect, useRef, useState } from 'react'
import {
  AlertCircle,
  ArrowDownToLine,
  ArrowUpFromLine,
  CheckCircle2,
  Copy,
  Download,
  FileCode,
  Layers,
  Network,
  RefreshCw,
  Sparkles,
  UploadCloud,
} from 'lucide-react'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { Dialog } from '@/components/ui/dialog'
import { toast } from '@/components/ui/toast'
import { api, formatApiError } from '@/lib/api'
import { canvasApi } from '@/features/Canvas'
import {
  CONVERTER_FORMATS,
  ConverterFormat,
  FormatSpec,
  detectFormatFromContent,
  detectFormatFromFilename,
  downloadFile,
  summarizeProject,
} from '@/lib/topologyConverters'
import { converterModalState } from '@/lib/modals'
import { loadProject, running, useStore } from '@/lib/store'
import { cn } from '@/lib/utils'

export { converterModalState }

export function TopologyConverterModal() {
  const [open, setOpen] = useState(false)
  const [tab, setTab] = useState<'export' | 'import'>('export')
  const [format, setFormat] = useState<ConverterFormat>('clab')

  // Export states
  const [exportContent, setExportContent] = useState('')
  const [exportFilename, setExportFilename] = useState('')
  const [exportLoading, setExportLoading] = useState(false)
  const [copied, setCopied] = useState(false)

  // Import states
  const [importText, setImportText] = useState('')
  const [importFilename, setImportFilename] = useState('')
  const [importLoading, setImportLoading] = useState(false)
  const [importValidation, setImportValidation] = useState<{
    ok: boolean
    message?: string
    summary?: ReturnType<typeof summarizeProject>
    project?: any
  } | null>(null)

  const project = useStore((s) => s.project)
  const fileInputRef = useRef<HTMLInputElement>(null)

  // Register opener in global state
  useEffect(() => {
    return converterModalState.register((initialTab = 'export', initialFormat) => {
      setTab(initialTab)
      if (initialFormat) setFormat(initialFormat)
      setImportValidation(null)
      setOpen(true)
    })
  }, [])

  const currentSpec: FormatSpec =
    CONVERTER_FORMATS.find((f) => f.id === format) || CONVERTER_FORMATS[0]

  // Auto-refresh export preview when tab or format changes or modal opens
  useEffect(() => {
    if (!open || tab !== 'export') return
    let isCancelled = false
    setExportLoading(true)

    api
      .post<{ format: string; filename: string; content: string }>(
        `/api/convert/export/${format}?preview=true`,
        { project }
      )
      .then((res) => {
        if (isCancelled) return
        setExportContent(res.content || '')
        setExportFilename(res.filename || `${project.name || 'topology'}${currentSpec.ext}`)
      })
      .catch((err: unknown) => {
        if (isCancelled) return
        toast(`Eksport xatosi (${format}): ${formatApiError(err)}`, 'error')
        setExportContent('')
      })
      .finally(() => {
        if (!isCancelled) setExportLoading(false)
      })

    return () => {
      isCancelled = true
    }
  }, [open, tab, format, project])

  // Copy to clipboard
  const handleCopy = async () => {
    if (!exportContent) return
    try {
      await navigator.clipboard.writeText(exportContent)
      setCopied(true)
      toast('Kod xotiraga nusxalandi (Clipboard)', 'ok')
      setTimeout(() => setCopied(false), 2000)
    } catch {
      toast('Nusxalashda xatolik', 'error')
    }
  }

  // Download exported file
  const handleDownload = () => {
    if (!exportContent) return
    const fname = exportFilename || `${project.name || 'topology'}${currentSpec.ext}`
    downloadFile(exportContent, fname, currentSpec.mime)
    toast(`Fayl yuklandi: ${fname}`, 'ok')
  }

  // Handle file picker in Import
  const handleFileChange = async (e: React.ChangeEvent<HTMLInputElement>) => {
    const file = e.target.files?.[0]
    if (!file) return

    setImportFilename(file.name)
    const detected = detectFormatFromFilename(file.name)
    if (detected && detected !== format) {
      setFormat(detected)
    }

    try {
      const text = await file.text()
      setImportText(text)
      setImportValidation(null)
      // Check if format from content is clearer
      const contentDetected = detectFormatFromContent(text)
      if (contentDetected && contentDetected !== format && !detected) {
        setFormat(contentDetected)
      }
    } catch (err: any) {
      toast(`Faylni o'qishda xatolik: ${err.message}`, 'error')
    }
  }

  // Validate Import content (Dry-run)
  const handleValidateImport = async () => {
    const textToTest = importText.trim()
    if (!textToTest) {
      toast('Import uchun matn yoki fayl kiriting', 'warn')
      return
    }

    setImportLoading(true)
    setImportValidation(null)

    try {
      const importedProj = await api.post<any>(`/api/convert/import/${format}`, {
        content: textToTest,
      })
      const summary = summarizeProject(importedProj)
      setImportValidation({
        ok: true,
        message: `Sintaksis to'g'ri! ${summary.totalDevices} ta qurilma, ${summary.totalLinks} ta aloqa qovurg'asi aniqlandi.`,
        summary,
        project: importedProj,
      })
      toast("Sintaksis muvaffaqiyatli tekshirildi! Barcha qoidalar to'g'ri.", 'ok')
    } catch (err: unknown) {
      const msg = formatApiError(err, 'Topologiyani tahlil qilishda xatolik yuz berdi.')
      setImportValidation({
        ok: false,
        message: msg,
      })
      toast(`Import xatosi: ${msg}`, 'error')
    } finally {
      setImportLoading(false)
    }
  }

  // Load imported project onto canvas
  const handleApplyToCanvas = async () => {
    if (running()) {
      toast("Avval tarmoq simulyatsiyasini to'xtating", 'warn')
      return
    }

    let targetProject = importValidation?.project
    if (!targetProject) {
      const textToTest = importText.trim()
      if (!textToTest) {
        toast('Avval topologiya kodini kiriting', 'warn')
        return
      }
      try {
        setImportLoading(true)
        targetProject = await api.post<any>(`/api/convert/import/${format}`, {
          content: textToTest,
        })
      } catch (err: unknown) {
        setImportLoading(false)
        toast(`Import xatosi: ${formatApiError(err)}`, 'error')
        return
      }
    }

    if (!targetProject || !targetProject.devices) {
      toast("Yaroqli NetLab loyihasi topilmadi", 'error')
      return
    }

    if (
      useStore.getState().dirty &&
      !confirm("Saqlanmagan o'zgarishlar bor. Yangi topologiya ochilsinmi?")
    ) {
      return
    }

    loadProject(targetProject, true)
    setTimeout(() => canvasApi.fit(), 80)
    toast(
      `Topologiya kanvasga yuklandi (${Object.keys(targetProject.devices).length} ta qurilma)`,
      'ok'
    )
    setOpen(false)
  }

  const projSummary = summarizeProject(project)

  return (
    <Dialog
      open={open}
      onOpenChange={setOpen}
      title={
        <div className="flex items-center gap-2.5">
          <div className="grid h-8 w-8 place-items-center rounded-lg bg-primary/10 text-primary border border-primary/20">
            <Network className="h-4 w-4" />
          </div>
          <div>
            <div className="text-sm font-semibold tracking-tight text-foreground flex items-center gap-2">
              Universal Tarmoq Topologiyasi Konverteri
              <Badge variant="outline" className="text-[10px] py-0 px-1.5 font-normal border-primary/30 text-primary">
                v2.0 Universal
              </Badge>
            </div>
            <div className="text-[11px] font-normal text-muted-foreground">
              Containerlab (.clab.yml), GraphML, Graphviz DOT, Cisco CML va Packet Tracer (.pkt)
            </div>
          </div>
        </div>
      }
      className="w-[min(880px,96vw)] max-h-[90vh] p-4 gap-3.5"
    >
      {/* ─── Asosiy Tab Switcher (Import vs Export) ─── */}
      <div className="flex items-center justify-between border-b pb-2.5">
        <div className="flex items-center rounded-lg bg-muted/70 p-1 border border-border/50">
          <button
            onClick={() => setTab('export')}
            className={cn(
              'flex items-center gap-1.5 rounded-md px-3 py-1 text-xs font-medium transition-all',
              tab === 'export'
                ? 'bg-background text-foreground shadow-sm font-semibold'
                : 'text-muted-foreground hover:text-foreground'
            )}
          >
            <ArrowUpFromLine className="h-3.5 w-3.5 text-sky-400" />
            <span>Topologiyani Eksport qilish</span>
          </button>
          <button
            onClick={() => setTab('import')}
            className={cn(
              'flex items-center gap-1.5 rounded-md px-3 py-1 text-xs font-medium transition-all',
              tab === 'import'
                ? 'bg-background text-foreground shadow-sm font-semibold'
                : 'text-muted-foreground hover:text-foreground'
            )}
          >
            <ArrowDownToLine className="h-3.5 w-3.5 text-emerald-400" />
            <span>Topologiyani Import qilish</span>
          </button>
        </div>

        {/* Loyiha holati qisqacha ma'lumoti */}
        <div className="hidden sm:flex items-center gap-2 text-[11px] text-muted-foreground">
          <Layers className="h-3.5 w-3.5 text-primary" />
          <span>Loyiha: <strong className="text-foreground">{project.name || 'untitled'}</strong></span>
          <span className="text-border">|</span>
          <span>{projSummary.totalDevices} ta qurilma, {projSummary.totalLinks} ta aloqa</span>
        </div>
      </div>

      {/* ─── Format Tanlash Paneli (Format Pills) ─── */}
      <div className="flex flex-col gap-1.5">
        <label className="text-[11px] font-medium text-muted-foreground">
          Maqsadli Formatni Tanlang:
        </label>
        <div className="grid grid-cols-2 sm:grid-cols-5 gap-1.5">
          {CONVERTER_FORMATS.map((fmt) => {
            const active = format === fmt.id
            return (
              <button
                key={fmt.id}
                onClick={() => {
                  setFormat(fmt.id)
                  setImportValidation(null)
                }}
                className={cn(
                  'flex flex-col items-start rounded-lg border p-2 text-left transition-all',
                  active
                    ? 'border-primary bg-primary/10 shadow-sm ring-1 ring-primary/40'
                    : 'border-border/60 bg-card/50 hover:bg-accent hover:border-border'
                )}
              >
                <div className="flex items-center justify-between w-full">
                  <span className={cn('text-xs font-semibold', active ? 'text-primary' : 'text-foreground')}>
                    {fmt.name}
                  </span>
                  <span className="text-[10px] font-mono opacity-70">{fmt.ext}</span>
                </div>
                <span className="text-[10px] text-muted-foreground line-clamp-1 mt-0.5">
                  {fmt.badge}
                </span>
              </button>
            )
          })}
        </div>
        <div className="text-[11px] text-muted-foreground/90 bg-muted/40 rounded-md px-2.5 py-1.5 border border-border/40 mt-0.5">
          💡 <strong>{currentSpec.name} ({currentSpec.ext}):</strong> {currentSpec.description}
        </div>
      </div>

      {/* ─── EKSPORT TABI ─── */}
      {tab === 'export' && (
        <div className="flex flex-col gap-2.5">
          <div className="flex items-center justify-between">
            <div className="flex items-center gap-2">
              <span className="text-xs font-semibold text-foreground">
                Jonli Kod Ko'rinishi (Live Preview):
              </span>
              <span className="text-[11px] font-mono text-muted-foreground bg-muted px-2 py-0.5 rounded">
                {exportFilename || `${project.name || 'topology'}${currentSpec.ext}`}
              </span>
            </div>
            <div className="flex items-center gap-1.5">
              <Button
                variant="outline"
                size="xs"
                onClick={handleCopy}
                disabled={!exportContent || exportLoading}
                className="h-7 text-xs gap-1"
              >
                {copied ? <CheckCircle2 className="h-3.5 w-3.5 text-emerald-500" /> : <Copy className="h-3.5 w-3.5" />}
                <span>{copied ? 'Nusxalandi' : 'Nusxalash'}</span>
              </Button>
              <Button
                size="xs"
                onClick={handleDownload}
                disabled={!exportContent || exportLoading}
                className="h-7 text-xs gap-1.5 bg-primary text-primary-foreground shadow-sm hover:bg-primary/90"
              >
                <Download className="h-3.5 w-3.5" />
                <span>Yuklab olish ({currentSpec.ext})</span>
              </Button>
            </div>
          </div>

          <div className="relative rounded-lg border border-border/70 bg-muted/30 overflow-hidden font-mono text-xs">
            {exportLoading && (
              <div className="absolute inset-0 bg-background/60 backdrop-blur-[1px] grid place-items-center z-10">
                <div className="flex items-center gap-2 text-xs text-muted-foreground animate-pulse">
                  <RefreshCw className="h-4 w-4 animate-spin text-primary" />
                  <span>{currentSpec.name} formati tayyorlanmoqda…</span>
                </div>
              </div>
            )}
            <textarea
              readOnly
              value={exportContent}
              placeholder={`${currentSpec.name} kodi bu yerda ko'rinadi…`}
              className="w-full h-72 resize-none bg-background/40 p-3 text-[11px] font-mono text-foreground focus:outline-none overflow-auto leading-relaxed selection:bg-primary/30"
            />
          </div>
        </div>
      )}

      {/* ─── IMPORT TABI ─── */}
      {tab === 'import' && (
        <div className="flex flex-col gap-2.5">
          {/* Fayl yuklash yoki sudrab tashlash zonasi */}
          <div
            onClick={() => fileInputRef.current?.click()}
            className="flex flex-col items-center justify-center gap-1.5 rounded-lg border-2 border-dashed border-border/70 hover:border-primary/60 bg-muted/20 hover:bg-muted/40 p-3.5 text-center cursor-pointer transition-colors"
          >
            <input
              ref={fileInputRef}
              type="file"
              accept={currentSpec.accept}
              onChange={handleFileChange}
              className="hidden"
            />
            <div className="flex items-center gap-2 text-xs text-foreground font-medium">
              <UploadCloud className="h-4 w-4 text-primary" />
              <span>Faylni yuklash uchun bosing yoki shu yerga tashlang</span>
              <span className="text-[10px] text-muted-foreground font-mono">({currentSpec.accept})</span>
            </div>
            {importFilename && (
              <div className="flex items-center gap-1.5 text-[11px] text-emerald-600 dark:text-emerald-400 font-mono">
                <FileCode className="h-3.5 w-3.5" />
                <span>Tanlangan fayl: {importFilename}</span>
              </div>
            )}
          </div>

          {/* Matn kiritish oynasi */}
          <div className="flex flex-col gap-1">
            <div className="flex items-center justify-between text-xs">
              <span className="font-semibold text-foreground">
                yoki topologiya matnini bevosita kiriting:
              </span>
              <button
                type="button"
                onClick={() => {
                  setImportText(currentSpec.sampleSnippet)
                  setImportValidation(null)
                }}
                className="text-[11px] text-primary hover:underline flex items-center gap-1"
              >
                <Sparkles className="h-3 w-3" />
                Namuna matnni to'ldirish
              </button>
            </div>
            <textarea
              value={importText}
              onChange={(e) => {
                setImportText(e.target.value)
                setImportValidation(null)
                const detected = detectFormatFromContent(e.target.value)
                if (detected && detected !== format) {
                  // Do not force switch automatically, but inform user
                }
              }}
              placeholder={`${currentSpec.name} kodi (${currentSpec.ext}) yoki mazmunini shu yerga joylang (Paste)…`}
              className="w-full h-56 resize-none rounded-lg border border-border/70 bg-background/50 p-3 text-[11px] font-mono text-foreground focus:outline-none focus:ring-1 focus:ring-primary overflow-auto leading-relaxed"
            />
          </div>

          {/* Validatsiya xabari (Tekshiruv natijasi) */}
          {importValidation && (
            <div
              className={cn(
                'rounded-lg p-2.5 border text-xs flex flex-col gap-1 animate-in fade-in-50',
                importValidation.ok
                  ? 'bg-emerald-500/10 border-emerald-500/30 text-emerald-700 dark:text-emerald-300'
                  : 'bg-rose-500/10 border-rose-500/30 text-rose-700 dark:text-rose-300'
              )}
            >
              <div className="flex items-center gap-2 font-medium">
                {importValidation.ok ? (
                  <CheckCircle2 className="h-4 w-4 text-emerald-500 shrink-0" />
                ) : (
                  <AlertCircle className="h-4 w-4 text-rose-500 shrink-0" />
                )}
                <span>{importValidation.message}</span>
              </div>

              {importValidation.ok && importValidation.summary && (
                <div className="flex flex-wrap items-center gap-1.5 mt-1 text-[11px]">
                  {Object.entries(importValidation.summary.byType).map(([type, count]) => (
                    <span key={type} className="bg-background/80 px-2 py-0.5 rounded border border-border/50 font-mono">
                      {count}x {type}
                    </span>
                  ))}
                  <span className="bg-background/80 px-2 py-0.5 rounded border border-border/50 font-mono">
                    {importValidation.summary.totalLinks} ta link
                  </span>
                </div>
              )}
            </div>
          )}

          {/* Import tugmalari */}
          <div className="flex items-center justify-end gap-2 mt-1">
            <Button
              variant="outline"
              size="sm"
              onClick={handleValidateImport}
              disabled={importLoading || !importText.trim()}
              className="h-8 text-xs gap-1.5"
            >
              {importLoading ? <RefreshCw className="h-3.5 w-3.5 animate-spin" /> : <CheckCircle2 className="h-3.5 w-3.5" />}
              <span>Sintaksisni tekshirish</span>
            </Button>
            <Button
              size="sm"
              onClick={handleApplyToCanvas}
              disabled={importLoading || !importText.trim()}
              className="h-8 text-xs gap-1.5 bg-emerald-600 text-white hover:bg-emerald-500 shadow-sm"
            >
              <ArrowDownToLine className="h-3.5 w-3.5" />
              <span>Kanvasga ochish (Open in Canvas)</span>
            </Button>
          </div>
        </div>
      )}
    </Dialog>
  )
}
