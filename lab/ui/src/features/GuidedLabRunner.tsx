import { useEffect, useState, useMemo } from 'react'
import {
  Award,
  CheckCircle2,
  XCircle,
  AlertCircle,
  Sparkles,
  ChevronDown,
  ChevronRight,
  Copy,
  Check,
  Download,
  RefreshCw,
  Play,
  BookOpen,
  Terminal,
  GraduationCap,
  ShieldCheck,
  HelpCircle,
  X,
} from 'lucide-react'
import { Badge } from '@/components/ui/badge'
import { Button } from '@/components/ui/button'
import { toast } from '@/components/ui/toast'
import { api, formatApiError } from '@/lib/api'
import { useStore, type Win } from '@/lib/store'
import { cn } from '@/lib/utils'
import { WindowFrame } from './WindowFrame'

export interface StepHints {
  tier1: string
  tier2: string
  tier3_autofix_available: boolean
}

export interface GuidedStep {
  step_id: string
  name: string
  points: number
  remediation_hint?: string
  hints: StepHints
}

export interface GuidedLab {
  lab_id: string
  title: string
  description: string
  max_score: number
  passing_threshold_pct: number
  steps_count: number
  steps: GuidedStep[]
}

export interface StepStatus {
  passed: boolean
  points_awarded: number
  max_points: number
  feedback: string
  remediation_hint?: string
  checking?: boolean
  fixing?: boolean
}

export interface CertificateData {
  certificate_id: string
  student_name: string
  lab_id: string
  lab_title: string
  score: number
  max_score: number
  percentage: number
  grade_letter: string
  status: string
  passed: boolean
  issued_at: string
  issuer: string
  verification_hash: string
  signature_algorithm: string
  certificate_svg: string
}

export interface GuidedLabRunnerProps {
  win?: Win
  embedded?: boolean
  onClose?: () => void
}

export function GuidedLabRunner({ win, embedded = false, onClose }: GuidedLabRunnerProps) {
  const project = useStore((s) => s.project)
  const [labs, setLabs] = useState<GuidedLab[]>([])
  const [selectedLabId, setSelectedLabId] = useState<string>('lab1')
  const [stepsStatus, setStepsStatus] = useState<Record<string, StepStatus>>({})
  const [expandedHints, setExpandedHints] = useState<Record<string, boolean>>({})
  const [activeTier, setActiveTier] = useState<Record<string, 'tier1' | 'tier2' | 'tier3'>>({})
  const [loadingLabs, setLoadingLabs] = useState(false)
  const [checkingAll, setCheckingAll] = useState(false)
  const [copiedKey, setCopiedKey] = useState<string | null>(null)

  // Certificate Modal State
  const [certModalOpen, setCertModalOpen] = useState(false)
  const [studentName, setStudentName] = useState('Talaba')
  const [certificate, setCertificate] = useState<CertificateData | null>(null)
  const [generatingCert, setGeneratingCert] = useState(false)

  // Laboratoriyalar ro'yxatini olish
  const fetchLabs = async () => {
    try {
      setLoadingLabs(true)
      const res = await api.get<{ ok: boolean; labs: GuidedLab[] }>('/api/education/guided/labs')
      const list = res.labs || []
      setLabs(list)
      if (list.length > 0 && !selectedLabId) {
        setSelectedLabId(list[0].lab_id)
      }
    } catch (e: unknown) {
      toast("Guided laboratoriyalarni yuklab bo'lmadi: " + formatApiError(e), 'error')
    } finally {
      setLoadingLabs(false)
    }
  }

  useEffect(() => {
    fetchLabs()
  }, [])

  const currentLab = useMemo(() => {
    return labs.find((l) => l.lab_id === selectedLabId) || labs[0]
  }, [labs, selectedLabId])

  // Tanlangan lab o'zgarganda statuslarni tozalash
  useEffect(() => {
    if (currentLab) {
      const initial: Record<string, StepStatus> = {}
      currentLab.steps.forEach((s) => {
        initial[s.step_id] = {
          passed: false,
          points_awarded: 0,
          max_points: s.points,
          feedback: "Hali tekshirilmagan. 'Tekshirish' tugmasini bosing.",
        }
      })
      setStepsStatus(initial)
      setCertificate(null)
    }
  }, [selectedLabId, currentLab])

  // Qadamni tekshirish (Single Step Check)
  const handleCheckStep = async (stepId: string) => {
    if (!currentLab) return

    setStepsStatus((prev) => ({
      ...prev,
      [stepId]: {
        ...(prev[stepId] || { passed: false, points_awarded: 0, max_points: 20, feedback: '' }),
        checking: true,
      },
    }))

    try {
      const res = await api.post<{
        ok: boolean
        passed: boolean
        points_awarded: number
        max_points: number
        feedback: string
        remediation_hint?: string
      }>('/api/education/guided/check', {
        lab_id: currentLab.lab_id,
        step_id: stepId,
        project: project,
      })

      setStepsStatus((prev) => ({
        ...prev,
        [stepId]: {
          passed: res.passed,
          points_awarded: res.points_awarded,
          max_points: res.max_points,
          feedback: res.feedback || (res.passed ? 'Qadam muvaffaqiyatli bajarildi!' : 'Qadam bajarilmagan.'),
          remediation_hint: res.remediation_hint,
          checking: false,
        },
      }))

      if (res.passed) {
        toast(`Qadam muvaffaqiyatli o'tdi (+${res.points_awarded} ball)`, 'ok')
      } else {
        toast(`Qadam talablari to'liq emas: ${res.feedback}`, 'error')
      }
    } catch (e: unknown) {
      const msg = formatApiError(e)
      setStepsStatus((prev) => ({
        ...prev,
        [stepId]: {
          ...(prev[stepId] || { passed: false, points_awarded: 0, max_points: 20, feedback: '' }),
          checking: false,
          feedback: 'Tekshirishda xatolik: ' + msg,
        },
      }))
      toast('Tekshirishda xatolik: ' + msg, 'error')
    }
  }

  // Barcha qadamlarni ketma-ket tekshirish (Check All Steps)
  const handleCheckAll = async () => {
    if (!currentLab || checkingAll) return
    setCheckingAll(true)

    try {
      let earned = 0
      let total = 0
      for (const step of currentLab.steps) {
        setStepsStatus((prev) => ({
          ...prev,
          [step.step_id]: { ...prev[step.step_id], checking: true },
        }))

        const res = await api.post<any>('/api/education/guided/check', {
          lab_id: currentLab.lab_id,
          step_id: step.step_id,
          project: project,
        })

        earned += res.points_awarded
        total += res.max_points

        setStepsStatus((prev) => ({
          ...prev,
          [step.step_id]: {
            passed: res.passed,
            points_awarded: res.points_awarded,
            max_points: res.max_points,
            feedback: res.feedback,
            remediation_hint: res.remediation_hint,
            checking: false,
          },
        }))
      }

      const pct = Math.round((earned / Math.max(total, 1)) * 100)
      if (pct >= currentLab.passing_threshold_pct) {
        toast(`Tabriklaymiz! Lab yakunlandi: ${pct}% ball (${earned}/${total}). Sertifikat olishingiz mumkin!`, 'ok')
      } else {
        toast(`Tekshiruv yakunlandi: ${pct}% (${earned}/${total}). Barcha talablarni to'liq bajaring.`, 'error')
      }
    } catch (e: unknown) {
      toast('Barchasini tekshirishda xatolik: ' + formatApiError(e), 'error')
    } finally {
      setCheckingAll(false)
    }
  }

  // Tier 3: Avto-tuzatish (Auto-Fix)
  const handleAutoFix = async (stepId: string) => {
    if (!currentLab) return

    setStepsStatus((prev) => ({
      ...prev,
      [stepId]: { ...prev[stepId], fixing: true },
    }))

    try {
      const res = await api.post<{
        ok: boolean
        modified: boolean
        message: string
        project?: any
        step_result?: any
      }>('/api/education/guided/autofix', {
        lab_id: currentLab.lab_id,
        step_id: stepId,
        project: project,
      })

      if (res.project) {
        useStore.setState({ project: res.project })
      }

      if (res.step_result) {
        setStepsStatus((prev) => ({
          ...prev,
          [stepId]: {
            passed: res.step_result.passed,
            points_awarded: res.step_result.points_awarded,
            max_points: res.step_result.max_points,
            feedback: res.step_result.feedback,
            remediation_hint: res.step_result.remediation_hint,
            fixing: false,
          },
        }))
      } else {
        await handleCheckStep(stepId)
      }

      toast(res.message || "Avto-tuzatish muvaffaqiyatli qo'llandi!", 'ok')
    } catch (e: unknown) {
      setStepsStatus((prev) => ({
        ...prev,
        [stepId]: { ...prev[stepId], fixing: false },
      }))
      toast('Avto-tuzatishda xatolik: ' + formatApiError(e), 'error')
    }
  }

  // Nusxa olish yordamchisi (CLI copy)
  const handleCopyCli = (text: string, key: string) => {
    navigator.clipboard.writeText(text)
    setCopiedKey(key)
    setTimeout(() => setCopiedKey(null), 2000)
    toast('CLI buyruqlari buferga nusxalandi', 'info')
  }

  // Sertifikat so'rash (Generate Certificate)
  const handleGenerateCertificate = async () => {
    if (!currentLab) return
    setGeneratingCert(true)

    try {
      const res = await api.post<{ ok: boolean; certificate: CertificateData }>(
        '/api/education/guided/certificate',
        {
          student_name: studentName.trim() || 'Talaba',
          lab_id: currentLab.lab_id,
          score: currentScore,
          max_score: maxScore,
        }
      )
      setCertificate(res.certificate)
      toast("Rasmiy SHA-256 sertifikat muvaffaqiyatli generatsiya qilindi!", 'ok')
    } catch (e: unknown) {
      toast("Sertifikat yaratishda xatolik: " + formatApiError(e), 'error')
    } finally {
      setGeneratingCert(false)
    }
  }

  // Sertifikat SVG yuklab olish
  const downloadSvg = () => {
    if (!certificate || !certificate.certificate_svg) return
    const blob = new Blob([certificate.certificate_svg], { type: 'image/svg+xml;charset=utf-8' })
    const url = URL.createObjectURL(blob)
    const a = document.createElement('a')
    a.href = url
    a.download = `Certificate_${certificate.certificate_id}.svg`
    a.click()
    URL.revokeObjectURL(url)
    toast('Sertifikat SVG formati yuklab olindi', 'ok')
  }

  // Sertifikat JSON yuklab olish
  const downloadJson = () => {
    if (!certificate) return
    const blob = new Blob([JSON.stringify(certificate, null, 2)], { type: 'application/json' })
    const url = URL.createObjectURL(blob)
    const a = document.createElement('a')
    a.href = url
    a.download = `Certificate_${certificate.certificate_id}.json`
    a.click()
    URL.revokeObjectURL(url)
    toast('Sertifikat JSON ma\'lumotlari yuklab olindi', 'info')
  }

  // Umumiy ball va foiz hisoblash
  const { currentScore, maxScore, passedStepsCount, totalStepsCount, percentage, isPassed } = useMemo(() => {
    if (!currentLab) {
      return { currentScore: 0, maxScore: 100, passedStepsCount: 0, totalStepsCount: 0, percentage: 0, isPassed: false }
    }
    let cur = 0
    let mx = 0
    let passCnt = 0
    currentLab.steps.forEach((s) => {
      const st = stepsStatus[s.step_id]
      if (st) {
        cur += st.points_awarded
        mx += st.max_points
        if (st.passed) passCnt++
      } else {
        mx += s.points
      }
    })
    const pct = Math.round((cur / Math.max(mx, 1)) * 100)
    const passed = pct >= currentLab.passing_threshold_pct
    return {
      currentScore: cur,
      maxScore: mx,
      passedStepsCount: passCnt,
      totalStepsCount: currentLab.steps.length,
      percentage: pct,
      isPassed: passed,
    }
  }, [currentLab, stepsStatus])

  const gradeLetter = useMemo(() => {
    if (percentage >= 95) return 'A+'
    if (percentage >= 90) return 'A'
    if (percentage >= 80) return 'B'
    if (percentage >= 70) return 'C'
    if (percentage >= 60) return 'D'
    return 'F'
  }, [percentage])

  const content = (
    <div className="flex h-full w-full flex-col gap-3 overflow-hidden bg-background p-3 text-foreground">
      {/* ─── Yuqori Banner: Lab Tanlash & Boshqaruv ─── */}
      <div className="flex flex-wrap items-center justify-between gap-3 rounded-xl border bg-card/60 p-3.5 shadow-sm">
        <div className="flex items-center gap-3">
          <div className="flex h-11 w-11 items-center justify-center rounded-xl bg-amber-500/10 text-amber-500 border border-amber-500/20 shadow-inner">
            <GraduationCap className="h-6 w-6" />
          </div>
          <div>
            <div className="flex items-center gap-2">
              <span className="font-bold text-sm text-foreground">Cisco NetAcad Guided Lab Runner</span>
              <Badge variant="outline" className="border-amber-500/40 text-amber-500 font-mono text-[10px]">
                Interactive Auto-Scorer
              </Badge>
            </div>
            <p className="text-xs text-muted-foreground mt-0.5 max-w-xl line-clamp-1">
              Bosqichma-bosqich yo'riqnoma, 3-darajali progressiv maslahatlar va SHA-256 sertifikatlashtirish.
            </p>
          </div>
        </div>

        {/* Boshqaruv tugmalari */}
        <div className="flex items-center gap-2">
          {/* Lab Tanlash Menyusi */}
          <select
            value={selectedLabId}
            onChange={(e) => setSelectedLabId(e.target.value)}
            className="h-8 rounded-lg border border-border bg-background px-2.5 text-xs font-medium text-foreground shadow-sm focus:outline-none focus:ring-1 focus:ring-primary"
            disabled={loadingLabs}
          >
            {labs.map((l) => (
              <option key={l.lab_id} value={l.lab_id}>
                {l.title} ({l.steps_count} qadam)
              </option>
            ))}
          </select>

          <Button
            size="sm"
            onClick={handleCheckAll}
            disabled={checkingAll}
            className="gap-1.5 shadow-sm bg-primary text-primary-foreground font-semibold hover:bg-primary/90 h-8"
          >
            {checkingAll ? <RefreshCw className="h-3.5 w-3.5 animate-spin" /> : <Play className="h-3.5 w-3.5 fill-current" />}
            <span>{checkingAll ? 'Tekshirilmoqda...' : 'Barchasini Tekshirish'}</span>
          </Button>

          <Button
            size="sm"
            variant={isPassed ? 'default' : 'outline'}
            onClick={() => setCertModalOpen(true)}
            className={cn(
              'gap-1.5 h-8 font-semibold transition-all',
              isPassed ? 'bg-amber-600 hover:bg-amber-500 text-white shadow-md animate-pulse' : 'text-muted-foreground'
            )}
          >
            <Award className="h-3.5 w-3.5" />
            <span>Sertifikat Olish</span>
          </Button>

          {onClose && (
            <Button size="icon" variant="ghost" className="h-8 w-8 ml-1" onClick={onClose}>
              <X className="h-4 w-4" />
            </Button>
          )}
        </div>
      </div>

      {/* ─── Progress va Ballar Paneli ─── */}
      <div className="grid grid-cols-1 md:grid-cols-4 gap-3 rounded-xl border bg-card/40 p-3 shadow-sm">
        {/* Progress Bar */}
        <div className="md:col-span-2 flex flex-col justify-center gap-1.5">
          <div className="flex justify-between items-center text-xs">
            <span className="font-semibold text-muted-foreground">Umumiy Natija:</span>
            <span className="font-bold text-foreground">
              {currentScore} / {maxScore} ball ({percentage}%)
            </span>
          </div>
          <div className="h-2.5 w-full bg-muted/60 rounded-full overflow-hidden border border-border/50">
            <div
              className={cn(
                'h-full transition-all duration-500 rounded-full',
                percentage >= 70 ? 'bg-emerald-500' : percentage >= 40 ? 'bg-amber-500' : 'bg-rose-500'
              )}
              style={{ width: `${percentage}%` }}
            />
          </div>
          <div className="flex justify-between text-[10px] text-muted-foreground">
            <span>O'tish chegarasi: {currentLab?.passing_threshold_pct || 70}%</span>
            <span>{passedStepsCount} / {totalStepsCount} qadam bajarildi</span>
          </div>
        </div>

        {/* Holat & Baho */}
        <div className="flex items-center gap-3 border-t md:border-t-0 md:border-l border-border/60 pl-0 md:pl-3">
          <div className="flex h-9 w-9 items-center justify-center rounded-lg bg-primary/10 text-primary font-black text-lg">
            {gradeLetter}
          </div>
          <div className="flex flex-col">
            <span className="text-[10px] uppercase tracking-wider text-muted-foreground font-semibold">Baho</span>
            <span className="text-xs font-bold text-foreground">
              {percentage >= 90 ? "A'lo (Honor Roll)" : percentage >= 70 ? "Muvaffaqiyatli (Passed)" : "Qayta urinish kerak"}
            </span>
          </div>
        </div>

        {/* Sertifikat holati */}
        <div className="flex items-center gap-3 border-t md:border-t-0 md:border-l border-border/60 pl-0 md:pl-3">
          <div
            className={cn(
              'flex h-9 w-9 items-center justify-center rounded-lg border',
              isPassed
                ? 'bg-emerald-500/10 text-emerald-500 border-emerald-500/30'
                : 'bg-muted/30 text-muted-foreground border-border'
            )}
          >
            <ShieldCheck className="h-5 w-5" />
          </div>
          <div className="flex flex-col">
            <span className="text-[10px] uppercase tracking-wider text-muted-foreground font-semibold">Sertifikat</span>
            <span className="text-xs font-bold text-foreground">
              {isPassed ? "Tasdiqlashga tayyor" : "70% to'plash kerak"}
            </span>
          </div>
        </div>
      </div>

      {/* ─── Qadamlar Ro'yxati (Checklist & HUD Cards) ─── */}
      <div className="flex-1 min-h-0 overflow-y-auto space-y-2.5 pr-1">
        {currentLab?.steps.map((step, idx) => {
          const status = stepsStatus[step.step_id] || {
            passed: false,
            points_awarded: 0,
            max_points: step.points,
            feedback: '',
          }
          const isExpanded = !!expandedHints[step.step_id]
          const currentTier = activeTier[step.step_id] || 'tier1'

          return (
            <div
              key={step.step_id}
              className={cn(
                'rounded-xl border transition-all duration-200 shadow-sm overflow-hidden',
                status.passed
                  ? 'border-emerald-500/40 bg-emerald-500/5'
                  : 'border-border/70 bg-card/40 hover:border-border'
              )}
            >
              {/* Card Bosh qismi */}
              <div className="flex flex-wrap items-center justify-between gap-2 p-3">
                <div className="flex items-center gap-3 min-w-0">
                  {/* Status Ikonkasi */}
                  <div className="flex-shrink-0">
                    {status.checking ? (
                      <RefreshCw className="h-5 w-5 animate-spin text-primary" />
                    ) : status.passed ? (
                      <CheckCircle2 className="h-5 w-5 text-emerald-500" />
                    ) : (
                      <XCircle className="h-5 w-5 text-muted-foreground/60" />
                    )}
                  </div>

                  <div className="min-w-0">
                    <div className="flex items-center gap-2 flex-wrap">
                      <span className="font-semibold text-xs text-foreground">
                        {idx + 1}. {step.name}
                      </span>
                      <Badge
                        variant={status.passed ? 'default' : 'outline'}
                        className={cn(
                          'text-[10px] font-mono h-4 px-1.5',
                          status.passed
                            ? 'bg-emerald-600 text-white border-transparent'
                            : 'border-muted-foreground/30 text-muted-foreground'
                        )}
                      >
                        {status.points_awarded} / {step.points} ball
                      </Badge>
                    </div>
                    {status.feedback && (
                      <p
                        className={cn(
                          'text-[11px] mt-0.5 line-clamp-2',
                          status.passed ? 'text-emerald-600 dark:text-emerald-400' : 'text-muted-foreground'
                        )}
                      >
                        {status.feedback}
                      </p>
                    )}
                  </div>
                </div>

                {/* Tugmalar */}
                <div className="flex items-center gap-2 flex-shrink-0">
                  <Button
                    size="xs"
                    variant="outline"
                    onClick={() =>
                      setExpandedHints((prev) => ({
                        ...prev,
                        [step.step_id]: !prev[step.step_id],
                      }))
                    }
                    className="gap-1 text-[11px] h-7"
                  >
                    <HelpCircle className="h-3.5 w-3.5 text-amber-500" />
                    <span>Maslahatlar</span>
                    {isExpanded ? <ChevronDown className="h-3 w-3" /> : <ChevronRight className="h-3 w-3" />}
                  </Button>

                  <Button
                    size="xs"
                    onClick={() => handleCheckStep(step.step_id)}
                    disabled={status.checking}
                    className="gap-1 text-[11px] h-7"
                  >
                    {status.checking ? (
                      <RefreshCw className="h-3 w-3 animate-spin" />
                    ) : (
                      <Check className="h-3 w-3" />
                    )}
                    <span>Tekshirish</span>
                  </Button>
                </div>
              </div>

              {/* ─── 3-Darajali Maslahatlar (Progressive Hints Accordion) ─── */}
              {isExpanded && (
                <div className="border-t border-border/60 bg-muted/20 p-3">
                  {/* Tier Tanlash Tablari */}
                  <div className="flex items-center gap-1.5 mb-2.5 border-b border-border/50 pb-2">
                    <button
                      onClick={() =>
                        setActiveTier((prev) => ({ ...prev, [step.step_id]: 'tier1' }))
                      }
                      className={cn(
                        'flex items-center gap-1.5 px-2.5 py-1 rounded-md text-xs font-medium transition-colors',
                        currentTier === 'tier1'
                          ? 'bg-primary text-primary-foreground font-semibold shadow-xs'
                          : 'text-muted-foreground hover:text-foreground'
                      )}
                    >
                      <BookOpen className="h-3.5 w-3.5" />
                      <span>1-Daraja: Nazariya</span>
                    </button>

                    <button
                      onClick={() =>
                        setActiveTier((prev) => ({ ...prev, [step.step_id]: 'tier2' }))
                      }
                      className={cn(
                        'flex items-center gap-1.5 px-2.5 py-1 rounded-md text-xs font-medium transition-colors',
                        currentTier === 'tier2'
                          ? 'bg-primary text-primary-foreground font-semibold shadow-xs'
                          : 'text-muted-foreground hover:text-foreground'
                      )}
                    >
                      <Terminal className="h-3.5 w-3.5" />
                      <span>2-Daraja: CLI Sintaksisi</span>
                    </button>

                    <button
                      onClick={() =>
                        setActiveTier((prev) => ({ ...prev, [step.step_id]: 'tier3' }))
                      }
                      className={cn(
                        'flex items-center gap-1.5 px-2.5 py-1 rounded-md text-xs font-medium transition-colors',
                        currentTier === 'tier3'
                          ? 'bg-amber-500 text-white font-semibold shadow-xs'
                          : 'text-amber-500/80 hover:text-amber-500'
                      )}
                    >
                      <Sparkles className="h-3.5 w-3.5" />
                      <span>3-Daraja: Avto-tuzatish</span>
                    </button>
                  </div>

                  {/* Tier 1 Kontenti: Nazariya */}
                  {currentTier === 'tier1' && (
                    <div className="space-y-1.5 text-xs text-muted-foreground bg-background/50 rounded-lg p-2.5 border border-border/40">
                      <div className="flex items-center gap-1.5 font-semibold text-foreground text-xs mb-1">
                        <AlertCircle className="h-3.5 w-3.5 text-primary" />
                        <span>Nazariy Konseptsiya:</span>
                      </div>
                      <p className="leading-relaxed">
                        {step.hints.tier1 || step.remediation_hint || "Ushbu qadam bo'yicha ko'rsatma mavjud emas."}
                      </p>
                    </div>
                  )}

                  {/* Tier 2 Kontenti: CLI Sintaksisi */}
                  {currentTier === 'tier2' && (
                    <div className="relative rounded-lg bg-slate-950 p-3 font-mono text-[11px] text-slate-100 border border-slate-800">
                      <div className="flex justify-between items-center mb-1.5 pb-1 border-b border-slate-800 text-[10px] text-slate-400">
                        <span>Terminal Buyruqlari (Cisco IOS / Linux / FRR):</span>
                        <Button
                          size="xs"
                          variant="ghost"
                          onClick={() => handleCopyCli(step.hints.tier2, step.step_id)}
                          className="h-5 px-1.5 text-slate-300 hover:text-white hover:bg-slate-800 gap-1 text-[10px]"
                        >
                          {copiedKey === step.step_id ? <Check className="h-3 w-3 text-emerald-400" /> : <Copy className="h-3 w-3" />}
                          <span>{copiedKey === step.step_id ? 'Nusxalandi' : 'Nusxa olish'}</span>
                        </Button>
                      </div>
                      <pre className="overflow-x-auto whitespace-pre-wrap leading-relaxed text-emerald-400">
                        {step.hints.tier2 || "# Sozlash buyrug'ini kiriting"}
                      </pre>
                    </div>
                  )}

                  {/* Tier 3 Kontenti: Avto-Tuzatish (Auto-Fix) */}
                  {currentTier === 'tier3' && (
                    <div className="flex flex-col sm:flex-row items-start sm:items-center justify-between gap-3 rounded-lg border border-amber-500/30 bg-amber-500/10 p-3 text-xs">
                      <div>
                        <div className="flex items-center gap-1.5 font-semibold text-amber-500 mb-0.5">
                          <Sparkles className="h-4 w-4" />
                          <span>Avto-Tuzatish (Auto-Fix Engine)</span>
                        </div>
                        <p className="text-muted-foreground text-[11px]">
                          Agar ushbu qadamda xatolikka duch kelsangiz, tizim mos qurilma parametrlarini avtomatik
                          tarzda to'g'rilab beradi va qayta tekshiradi.
                        </p>
                      </div>

                      <Button
                        size="sm"
                        onClick={() => handleAutoFix(step.step_id)}
                        disabled={status.fixing}
                        className="bg-amber-600 hover:bg-amber-500 text-white font-semibold gap-1.5 flex-shrink-0 h-8"
                      >
                        {status.fixing ? <RefreshCw className="h-3.5 w-3.5 animate-spin" /> : <Sparkles className="h-3.5 w-3.5" />}
                        <span>{status.fixing ? 'Tuzatilmoqda...' : 'Avto-tuzatishni Qo\'llash'}</span>
                      </Button>
                    </div>
                  )}
                </div>
              )}
            </div>
          )
        })}
      </div>

      {/* ─── Rasmiy Sertifikat Modali (Certificate Modal) ─── */}
      {certModalOpen && (
        <div className="fixed inset-0 z-50 flex items-center justify-center bg-black/60 backdrop-blur-xs p-4">
          <div className="relative flex max-h-[90vh] w-full max-w-2xl flex-col rounded-2xl border border-border bg-card p-5 shadow-2xl">
            {/* Modal Yopish */}
            <button
              onClick={() => setCertModalOpen(false)}
              className="absolute right-4 top-4 rounded-lg p-1 text-muted-foreground hover:bg-accent hover:text-foreground"
            >
              <X className="h-5 w-5" />
            </button>

            {/* Modal Sarlavhasi */}
            <div className="flex items-center gap-3 mb-4">
              <div className="flex h-10 w-10 items-center justify-center rounded-xl bg-amber-500/20 text-amber-500 border border-amber-500/30">
                <Award className="h-6 w-6" />
              </div>
              <div>
                <h3 className="text-base font-bold text-foreground">Cisco NetAcad Rasmiy Sertifikati</h3>
                <p className="text-xs text-muted-foreground">
                  SHA-256 raqamli imzosi bilan himoyalangan, tekshiriluvchi rasmiy bitiruv hujjati.
                </p>
              </div>
            </div>

            {/* Talaba ismi kiritish */}
            <div className="flex items-center gap-2 mb-4">
              <input
                type="text"
                placeholder="Talabaning To'liq Ismi"
                value={studentName}
                onChange={(e) => setStudentName(e.target.value)}
                className="flex-1 h-9 rounded-lg border border-border bg-background px-3 text-xs text-foreground placeholder:text-muted-foreground focus:outline-none focus:ring-1 focus:ring-primary font-medium"
              />
              <Button
                size="sm"
                onClick={handleGenerateCertificate}
                disabled={generatingCert}
                className="h-9 gap-1.5 bg-primary text-primary-foreground font-semibold"
              >
                {generatingCert ? <RefreshCw className="h-4 w-4 animate-spin" /> : <ShieldCheck className="h-4 w-4" />}
                <span>Generatsiya Qilish</span>
              </Button>
            </div>

            {/* Sertifikat Ko'rinishi (Preview) */}
            <div className="flex-1 min-h-0 overflow-y-auto rounded-xl border border-border/80 bg-slate-950 p-2 flex items-center justify-center">
              {certificate?.certificate_svg ? (
                <div
                  className="w-full h-auto max-h-[360px] overflow-hidden flex items-center justify-center [&>svg]:w-full [&>svg]:h-auto rounded-lg"
                  dangerouslySetInnerHTML={{ __html: certificate.certificate_svg }}
                />
              ) : (
                <div className="flex flex-col items-center justify-center py-12 text-center text-muted-foreground gap-2">
                  <Award className="h-12 w-12 text-muted-foreground/40" />
                  <p className="text-xs max-w-sm">
                    Ismingizni kiriting va 'Generatsiya Qilish' tugmasini bosing. Sizga maxsus SHA-256 sertifikati yaratiladi.
                  </p>
                </div>
              )}
            </div>

            {/* Modal Pastki Qismi: Hash va Yuklab olish */}
            {certificate && (
              <div className="mt-4 flex flex-wrap items-center justify-between gap-3 border-t border-border pt-3">
                <div className="flex flex-col text-[11px] text-muted-foreground font-mono">
                  <span>ID: <strong className="text-foreground">{certificate.certificate_id}</strong></span>
                  <span className="truncate max-w-xs">Hash: {certificate.verification_hash.slice(0, 24)}...</span>
                </div>

                <div className="flex items-center gap-2">
                  <Button size="sm" variant="outline" onClick={downloadJson} className="h-8 gap-1.5 text-xs">
                    <Download className="h-3.5 w-3.5" />
                    <span>JSON Verifier</span>
                  </Button>
                  <Button size="sm" onClick={downloadSvg} className="h-8 gap-1.5 bg-emerald-600 hover:bg-emerald-500 text-white font-semibold text-xs">
                    <Download className="h-3.5 w-3.5" />
                    <span>Sertifikatni Yuklab Olish (SVG)</span>
                  </Button>
                </div>
              </div>
            )}
          </div>
        </div>
      )}
    </div>
  )

  if (embedded) {
    return content
  }

  if (win) {
    return (
      <WindowFrame win={win} title="Cisco NetAcad Guided Lab Runner">
        {content}
      </WindowFrame>
    )
  }

  return content
}
