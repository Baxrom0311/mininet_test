import test from 'node:test'
import assert from 'node:assert/strict'
import {slaComplianceLabel,slaCoverageLabel,slaMetricLabel} from '../.test-build/sla.js'

test('missing data never falls back to a success percentage',()=>{
  for(const value of [null,undefined,{compliance_pct:99.8,total_evaluations:0},
      {compliance_pct:100,complete_evaluations:0,total_evaluations:3,coverage_status:'partial'}]) {
    assert.equal(slaComplianceLabel(value),'—')
  }
})
test('a genuine zero and complete percentages are preserved',()=>{
  assert.equal(slaComplianceLabel({compliance_pct:0,complete_evaluations:2}),'0.0%')
  assert.equal(slaComplianceLabel({compliance_pct:50,complete_evaluations:2}),'50.0%')
  assert.equal(slaComplianceLabel({compliance_pct:NaN,complete_evaluations:2}),'—')
})
test('coverage distinguishes unavailable, no observations, partial and complete',()=>{
  assert.match(slaCoverageLabel(null),/mavjud emas/)
  assert.match(slaCoverageLabel({total_evaluations:0}),/o‘lchovlar yo‘q/)
  assert.match(slaCoverageLabel({total_evaluations:1,coverage_status:'partial'}),/Qisman/)
  assert.match(slaCoverageLabel({total_evaluations:1,coverage_status:'complete'}),/birgalikda/)
})
test('unmeasured metrics never claim normal status',()=>{
  assert.equal(slaMetricLabel(null,'jitter_ms'),'O‘lchanmagan')
  assert.equal(slaMetricLabel({metric_coverage:{loss_pct:{evaluations:0,violations:0}}},'loss_pct'),'O‘lchanmagan')
  assert.equal(slaMetricLabel({metric_coverage:{loss_pct:{evaluations:5,violations:2}}},'loss_pct'),'2 ta buzilish')
  assert.match(slaMetricLabel({metric_coverage:{rtt_ms:{evaluations:5,violations:0}}},'rtt_ms'),/5 ta tekshiruvda/)
})
