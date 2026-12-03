import { useEffect, useState } from 'react'
import {
  BookOpen,
  CheckCircle2,
  ChevronRight,
  Download,
  FileCheck,
  GraduationCap,
  HelpCircle,
  Play,
  RefreshCw,
  Sparkles,
  XCircle,
} from 'lucide-react'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { toast } from '@/components/ui/toast'
import { api, formatApiError } from '@/lib/api'
import { useStore, type Win } from '@/lib/store'
import { cn } from '@/lib/utils'
import { WindowFrame } from './WindowFrame'
import { GuidedLabRunner } from './GuidedLabRunner'

export interface LabSummary {
  lab_id: string
  title: string
  description: string
  max_score: number
  passing_threshold_pct: number
  items_count: number
}

export interface CheckItem {
  id?: string
  name?: string
  item?: string
  max_points: number
  awarded_points: number
  status: 'PASS' | 'FAIL'
  feedback?: string
  remediation_hint?: string
}

export interface GradeResult {
  lab_id: string
  title?: string
  total_score: number
  max_score: number
  percentage: number
  passed: boolean
  grade_letter: string
  checklist: CheckItem[]
  summary_feedback: string
}

export function EducationStudio({ win }: { win?: Win }) {
  const project = useStore((s) => s.project)
  const [viewMode, setViewMode] = useState<'guided' | 'classic'>('guided')
  const [labs, setLabs] = useState<LabSummary[]>([])
  const [selectedLabId, setSelectedLabId] = useState<string>('lab1')
  const [rubricDetails, setRubricDetails] = useState<any>(null)
  const [gradeResult, setGradeResult] = useState<GradeResult | null>(null)
  const [grading, setGrading] = useState(false)
  const [loadingLabs, setLoadingLabs] = useState(false)

  // Laboratoriyalar ro'yxatini olish
  const fetchLabs = async () => {
    try {
      setLoadingLabs(true)
      const res = await api.get<{ labs: LabSummary[] }>('/api/education/labs')
      const list = res.labs || []
      setLabs(list)
      if (list.length > 0 && !selectedLabId) {
        setSelectedLabId(list[0].lab_id)
      }
    } catch (e: unknown) {
      toast("Laboratoriyalarni yuklab bo'lmadi: " + formatApiError(e), 'error')
    } finally {
      setLoadingLabs(false)
    }
  }

  // Tanlangan laboratoriya rubrikasini olish
  const fetchRubric = async (labId: string) => {
    if (!labId) return
    try {
      const res = await api.get<any>(`/api/education/rubrics/${encodeURIComponent(labId)}`)
      setRubricDetails(res)
    } catch {
      // Fallback
    }
  }

  useEffect(() => {
    fetchLabs()
  }, [])

  useEffect(() => {
    if (selectedLabId) {
      fetchRubric(selectedLabId)
      setGradeResult(null)
    }
  }, [selectedLabId])

  // Joriy topologiya va konfiguratsiyani avtomatik baholash (Auto-Grade)
  const runAutoGrade = async () => {
    if (!selectedLabId) return
    try {
      setGrading(true)
      const submissionPayload = {
        lab_id: selectedLabId,
        submission: {
          devices: project.devices || {},
          links: project.links || {},
          controllers: project.controllers || {},
          scenarios: project.scenarios || {},
          notes: project.notes || '',
        },
      }
      const res = await api.post<GradeResult>('/api/education/grade', submissionPayload)
      setGradeResult(res)
      if (res.passed) {
        toast(`Muvaffaqiyatli topshirildi: ${res.percentage.toFixed(1)}% (Baho: ${res.grade_letter})!`, 'ok')
      } else {
        toast(`Qoniqarsiz: ${res.percentage.toFixed(1)}% to'plandi. Qaytadan urinib ko'ring.`, 'warn')
      }
    } catch (e: unknown) {
      toast('Baholash xatosi: ' + formatApiError(e), 'error')
    } finally {
      setGrading(false)
    }
  }

  // Natijalarni JSON sertifikat sifatida yuklab olish
  const downloadCertificate = () => {
    if (!gradeResult) return
    const cert = {
      institution: 'NetLab Academy / Cisco NetAcad Emulation Hub',
      student_project: project.name || 'NetLab Project',
      timestamp: new Date().toISOString(),
      evaluation: gradeResult,
    }
    const blob = new Blob([JSON.stringify(cert, null, 2)], { type: 'application/json' })
    const url = URL.createObjectURL(blob)
    const a = document.createElement('a')
    a.href = url
    a.download = `${selectedLabId}_certificate_${Math.round(gradeResult.percentage)}pct.json`
    a.click()
    URL.revokeObjectURL(url)
    toast('Sertifikat muvaffaqiyatli yuklab olindi', 'ok')
  }

  const curLab = labs.find((l) => l.lab_id === selectedLabId) || labs[0]

  const content = (
    <div className="flex h-full w-full min-h-0 flex-1 flex-col gap-3 overflow-auto p-3">
      {/* Yuqori Header Banner */}
      <div className="flex flex-wrap items-center justify-between gap-3 rounded-xl border bg-card/60 p-3.5 shadow-sm">
        <div className="flex items-center gap-3">
          <div className="flex h-11 w-11 items-center justify-center rounded-xl bg-primary/10 text-primary border border-primary/20 shadow-inner">
            <GraduationCap className="h-6 w-6" />
          </div>
          <div>
            <div className="flex items-center gap-2">
              <span className="font-bold text-sm text-foreground">Cisco NetAcad Ta'lim & Avtomatik Baholash Markazi</span>
              <Badge variant="outline" className="border-primary/40 text-primary font-mono text-[10px]">
                Auto-Grader Engine
              </Badge>
            </div>
            <p className="text-xs text-muted-foreground mt-0.5">
              Tarmoq topologiyasi, IP manzillar, OSPF marshrutlash, VLAN trunking va xavfsizlik ACL qoidalarini avtomatlashtirilgan real-vaqt tekshiruvi.
            </p>
          </div>
        </div>

        <div className="flex items-center gap-2">
          {/* Mode Switcher */}
          <div className="flex items-center rounded-lg border border-border/60 bg-muted/50 p-0.5 text-xs">
            <button
              onClick={() => setViewMode('guided')}
              className={cn(
                'flex items-center gap-1.5 rounded-md px-2.5 py-1 text-xs font-semibold transition-all',
                viewMode === 'guided'
                  ? 'bg-amber-500 text-white shadow-xs'
                  : 'text-muted-foreground hover:text-foreground'
              )}
            >
              <Sparkles className="h-3.5 w-3.5" />
              <span>Interaktiv Guided Lab</span>
            </button>
            <button
              onClick={() => setViewMode('classic')}
              className={cn(
                'flex items-center gap-1.5 rounded-md px-2.5 py-1 text-xs font-semibold transition-all',
                viewMode === 'classic'
                  ? 'bg-primary text-primary-foreground shadow-xs'
                  : 'text-muted-foreground hover:text-foreground'
              )}
            >
              <FileCheck className="h-3.5 w-3.5" />
              <span>Klassik Baholovchi</span>
            </button>
          </div>

          {viewMode === 'classic' && (
            <Button
              size="sm"
              onClick={runAutoGrade}
              disabled={grading}
              className="gap-1.5 shadow-sm bg-primary text-primary-foreground font-semibold hover:bg-primary/90"
            >
              {grading ? <RefreshCw className="h-4 w-4 animate-spin" /> : <Play className="h-4 w-4 fill-current" />}
              <span>{grading ? 'Tekshirilmoqda...' : 'Topologiyani Baholash'}</span>
            </Button>
          )}

          {viewMode === 'classic' && gradeResult && (
            <Button size="sm" variant="outline" onClick={downloadCertificate} className="gap-1.5">
              <Download className="h-4 w-4" />
              <span>Sertifikat (JSON)</span>
            </Button>
          )}
        </div>
      </div>

      {viewMode === 'guided' ? (
        <div className="flex-1 min-h-0 overflow-hidden rounded-xl">
          <GuidedLabRunner embedded={true} />
        </div>
      ) : (
        /* Asosiy Ish Maydoni: Chapda laboratoriyalar ro'yxati, O'ngda natijalar va rubrika */
        <div className="grid min-h-[520px] flex-1 grid-cols-1 gap-3 lg:grid-cols-12">
        {/* Chap Panel (4 ustun): Laboratoriyalar katalogi */}
        <div className="flex flex-col gap-2 rounded-xl border bg-card/30 p-3 lg:col-span-4">
          <div className="flex items-center justify-between border-b pb-2">
            <span className="flex items-center gap-1.5 text-xs font-semibold text-foreground">
              <BookOpen className="h-4 w-4 text-primary" /> Laboratoriya Vazifalari
            </span>
            <Button size="icon" variant="ghost" className="h-6 w-6" onClick={fetchLabs} disabled={loadingLabs}>
              <RefreshCw className={cn('h-3.5 w-3.5', loadingLabs && 'animate-spin')} />
            </Button>
          </div>

          <div className="flex-1 space-y-2 overflow-auto pr-1">
            {labs.map((l) => {
              const isSel = l.lab_id === selectedLabId
              return (
                <div
                  key={l.lab_id}
                  onClick={() => setSelectedLabId(l.lab_id)}
                  className={cn(
                    'group cursor-pointer rounded-lg border p-3 transition-all hover:bg-accent/60',
                    isSel ? 'border-primary bg-primary/10 shadow-sm ring-1 ring-primary/40' : 'border-border/60 bg-card/50'
                  )}
                >
                  <div className="flex items-center justify-between">
                    <span className="font-semibold text-xs text-foreground group-hover:text-primary transition-colors">
                      {l.title}
                    </span>
                    <Badge variant="outline" className="text-[10px] font-mono">
                      {l.max_score} ball
                    </Badge>
                  </div>
                  <p className="mt-1 line-clamp-2 text-[11px] text-muted-foreground leading-relaxed">{l.description}</p>
                  <div className="mt-2 flex items-center justify-between text-[10.5px] text-muted-foreground border-t border-border/40 pt-1.5">
                    <span>O'tish chegarasi: <b className="text-foreground">{l.passing_threshold_pct}%</b></span>
                    <span className="flex items-center gap-0.5 text-primary">
                      Ko'rish <ChevronRight className="h-3 w-3" />
                    </span>
                  </div>
                </div>
              )
            })}
          </div>
        </div>

        {/* O'ng Panel (8 ustun): Baholash natijalari va rubrika checklist */}
        <div className="flex flex-col gap-3 lg:col-span-8">
          {gradeResult ? (
            /* 1. Baholash Natijalari (Score Card) */
            <div className="flex flex-col gap-3">
              {/* Score Card Header */}
              <div
                className={cn(
                  'flex flex-wrap items-center justify-between gap-4 rounded-xl border p-4 shadow-sm',
                  gradeResult.passed
                    ? 'border-emerald-500/30 bg-emerald-500/10'
                    : 'border-rose-500/30 bg-rose-500/10'
                )}
              >
                <div className="flex items-center gap-3.5">
                  <div
                    className={cn(
                      'flex h-14 w-14 items-center justify-center rounded-2xl border text-2xl font-black font-mono shadow-sm',
                      gradeResult.passed
                        ? 'border-emerald-500/40 bg-emerald-500/20 text-emerald-400'
                        : 'border-rose-500/40 bg-rose-500/20 text-rose-400'
                    )}
                  >
                    {gradeResult.grade_letter}
                  </div>
                  <div>
                    <div className="flex items-center gap-2">
                      <span className="text-base font-bold text-foreground">
                        {gradeResult.passed ? "Laboratoriya Muvaffaqiyatli Topshirildi!" : "Laboratoriya Talablari Bajarilmadi"}
                      </span>
                      <Badge
                        variant={gradeResult.passed ? 'default' : 'destructive'}
                        className={cn(
                          'text-xs font-semibold',
                          gradeResult.passed ? 'bg-emerald-500 text-white' : ''
                        )}
                      >
                        {gradeResult.passed ? 'PASSED' : 'FAILED'}
                      </Badge>
                    </div>
                    <div className="mt-1 text-xs text-muted-foreground">{gradeResult.summary_feedback}</div>
                  </div>
                </div>

                <div className="text-right">
                  <div className="text-3xl font-black font-mono text-foreground">
                    {gradeResult.total_score}
                    <span className="text-sm font-normal text-muted-foreground"> / {gradeResult.max_score}</span>
                  </div>
                  <div className="text-xs font-semibold text-primary font-mono">{gradeResult.percentage.toFixed(1)}%</div>
                </div>
              </div>

              {/* Vazifalar Tekshiruv Natijalari Jadvali */}
              <div className="rounded-xl border bg-card/40 p-3 shadow-sm">
                <div className="mb-2 flex items-center justify-between border-b pb-2">
                  <span className="flex items-center gap-1.5 text-xs font-semibold text-foreground">
                    <FileCheck className="h-4 w-4 text-primary" /> Mezonlar Bo'yicha Natijalar (Checklist)
                  </span>
                  <span className="text-[11px] text-muted-foreground">
                    {gradeResult.checklist.filter((c) => c.status === 'PASS').length} / {gradeResult.checklist.length} ta mezon o'tdi
                  </span>
                </div>

                <div className="space-y-2 overflow-auto max-h-[380px] pr-1">
                  {gradeResult.checklist.map((item, idx) => {
                    const isPass = item.status === 'PASS'
                    return (
                      <div
                        key={idx}
                        className={cn(
                          'flex flex-col gap-1.5 rounded-lg border p-3 transition-colors',
                          isPass
                            ? 'border-emerald-500/20 bg-emerald-500/5'
                            : 'border-rose-500/20 bg-rose-500/5'
                        )}
                      >
                        <div className="flex items-center justify-between">
                          <div className="flex items-center gap-2">
                            {isPass ? (
                              <CheckCircle2 className="h-4 w-4 text-emerald-400 shrink-0" />
                            ) : (
                              <XCircle className="h-4 w-4 text-rose-400 shrink-0" />
                            )}
                            <span className="text-xs font-semibold text-foreground">
                              {item.name || item.item || `Vazifa #${idx + 1}`}
                            </span>
                          </div>

                          <div className="flex items-center gap-2">
                            <span className="font-mono text-xs font-bold text-foreground">
                              {item.awarded_points} / {item.max_points} ball
                            </span>
                            <Badge
                              variant="outline"
                              className={cn(
                                'text-[10px] font-semibold',
                                isPass
                                  ? 'border-emerald-500/40 text-emerald-400 bg-emerald-500/10'
                                  : 'border-rose-500/40 text-rose-400 bg-rose-500/10'
                              )}
                            >
                              {item.status}
                            </Badge>
                          </div>
                        </div>

                        {/* Qayta ishlash / Tuzatish tavsiyasi */}
                        {(item.feedback || item.remediation_hint) && (
                          <div className="mt-1 flex items-start gap-1.5 rounded bg-background/60 p-2 text-[11px] text-muted-foreground border border-border/40">
                            <HelpCircle className="h-3.5 w-3.5 text-primary shrink-0 mt-0.5" />
                            <div>
                              <b className="text-foreground">Tavsiya: </b>
                              {item.feedback || item.remediation_hint}
                            </div>
                          </div>
                        )}
                      </div>
                    )
                  })}
                </div>
              </div>
            </div>
          ) : (
            /* 2. Laboratoriya Maqsadi va Rubrika Ko'rinishi (Topshirishdan oldin) */
            <div className="flex flex-col gap-3 rounded-xl border bg-card/40 p-4 shadow-sm">
              <div className="flex items-start justify-between border-b pb-3">
                <div>
                  <h3 className="text-base font-bold text-foreground">{curLab?.title || 'Laboratoriya Tanlang'}</h3>
                  <p className="mt-1 text-xs text-muted-foreground leading-relaxed">
                    {curLab?.description || "Chap menyudan laboratoriya topshirig'ini tanlang."}
                  </p>
                </div>
                <Badge variant="outline" className="text-xs font-mono border-primary/40 text-primary">
                  Maksimal: {curLab?.max_score || 100} ball
                </Badge>
              </div>

              {/* Rubrika mezonlari */}
              <div className="space-y-2">
                <span className="text-xs font-semibold text-foreground flex items-center gap-1.5">
                  <Sparkles className="h-3.5 w-3.5 text-primary" /> Baholash Mezonlari va Vazifalar
                </span>

                <div className="space-y-2 overflow-auto max-h-[340px] pr-1">
                  {(rubricDetails?.rubric || []).map((r: any, idx: number) => (
                    <div key={idx} className="flex items-start justify-between rounded-lg border bg-card/60 p-2.5 text-xs">
                      <div className="flex items-start gap-2">
                        <span className="flex h-5 w-5 items-center justify-center rounded-full bg-primary/20 text-primary font-mono text-[10px] font-bold">
                          {idx + 1}
                        </span>
                        <div>
                          <div className="font-semibold text-foreground">{r.name}</div>
                          {r.remediation_hint && (
                            <div className="text-[11px] text-muted-foreground mt-0.5">{r.remediation_hint}</div>
                          )}
                        </div>
                      </div>
                      <Badge variant="secondary" className="font-mono text-xs">
                        {r.points} ball
                      </Badge>
                    </div>
                  ))}
                </div>
              </div>

              <div className="mt-2 flex items-center justify-between rounded-lg border bg-primary/5 border-primary/20 p-3">
                <div className="text-xs text-muted-foreground">
                  Topologiyangizni tayyorlaganingizdan so'ng, uni avtomatik tekshirish uchun tugmani bosing:
                </div>
                <Button size="sm" onClick={runAutoGrade} disabled={grading} className="gap-1.5 font-semibold">
                  <Play className="h-3.5 w-3.5 fill-current" />
                  <span>Topologiyani Baholash</span>
                </Button>
              </div>
            </div>
          )}
        </div>
      </div>
      )}
    </div>
  )

  if (win) {
    return (
      <WindowFrame
        win={win}
        icon={<GraduationCap className="text-primary" />}
        title="Cisco NetAcad Auto-Grader"
        sub="Laboratoriya topshiriqlarini avtomatik baholash, ballar tahlili va sertifikatlash"
      >
        {content}
      </WindowFrame>
    )
  }

  return content
}
