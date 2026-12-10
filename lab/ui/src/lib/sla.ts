export type SlaMetric = 'rtt_ms' | 'jitter_ms' | 'loss_pct' | 'throughput_bps' | 'mos'
export type SlaSummary = {
  compliance_pct?: number | null
  total_evaluations?: number
  complete_evaluations?: number
  partial_evaluations?: number
  coverage_status?: 'no_data' | 'partial' | 'complete'
  metric_coverage?: Partial<Record<SlaMetric, { evaluations: number; violations: number }>>
  source_evaluations?: Record<string, number>
}

export function slaComplianceLabel(summary?: SlaSummary | null): string {
  const value = summary?.compliance_pct
  return (summary?.complete_evaluations || 0) > 0 && typeof value === 'number' && Number.isFinite(value)
    && value >= 0 && value <= 100 ? `${value.toFixed(1)}%` : '—'
}

export function slaCoverageLabel(summary?: SlaSummary | null): string {
  if (!summary) return 'SLA ma’lumotlari mavjud emas'
  if (!summary.total_evaluations) return 'Hali SLA baholash uchun o‘lchovlar yo‘q'
  if (summary.coverage_status !== 'complete') return 'Qisman o‘lchovlar: to‘liq SLA uchun ma’lumot yetishmaydi'
  return 'RTT, jitter, loss va throughput birgalikda baholangan'
}

export function slaMetricLabel(summary: SlaSummary | null | undefined, metric: SlaMetric): string {
  const counts = summary?.metric_coverage?.[metric]
  if (!counts || counts.evaluations <= 0) return 'O‘lchanmagan'
  if (counts.violations > 0) return `${counts.violations} ta buzilish`
  return `${counts.evaluations} ta tekshiruvda buzilish yo‘q`
}
