import type { Pipeline } from '@/lib/types'
import { cn } from '@/lib/utils'

export function LogBox({ text, err }: { text: string; err?: boolean }) {
  return (
    <pre
      className={cn(
        'max-h-56 shrink-0 overflow-auto whitespace-pre-wrap rounded-lg border bg-background/60 p-2.5 font-mono text-[11.5px]',
        err ? 'text-destructive' : 'text-muted-foreground'
      )}
    >
      {text}
    </pre>
  )
}

export function PipelineView({ data }: { data: Pipeline }) {
  const Box = ({ title, children }: { title: string; children: React.ReactNode }) => (
    <div className="flex min-w-[170px] flex-col gap-1.5 rounded-lg border bg-background/40 p-2.5">
      <div className="text-[10.5px] font-semibold uppercase tracking-wider text-muted-foreground">{title}</div>
      {children}
    </div>
  )
  const Node = ({ n, d, chips }: { n: string; d?: string; chips?: string[] }) => (
    <div className="rounded-md border bg-card/60 px-2 py-1.5 text-[11px]">
      <div className="font-mono font-semibold">{n}</div>
      {d && <div className="whitespace-pre-wrap font-mono text-muted-foreground">{d}</div>}
      {chips && (
        <div className="mt-1 flex flex-wrap gap-1">
          {chips.map((c) => (
            <span key={c} className="rounded border bg-muted px-1.5 font-mono text-[10px]">
              {c}
            </span>
          ))}
        </div>
      )}
    </div>
  )
  const Arrow = () => <div className="self-center text-lg text-muted-foreground">→</div>
  const extra = [
    data.headers?.length && 'Headerlar: ' + data.headers.join(', '),
    data.counters?.length && 'Counterlar: ' + data.counters.join(', '),
    data.registers?.length && 'Registerlar: ' + data.registers.map((r) => r.name + (r.size ? `[${r.size}]` : '')).join(', '),
  ].filter(Boolean)
  return (
    <div className="flex flex-col gap-2 p-3">
      <div className="flex items-stretch gap-2 overflow-x-auto pb-1">
        <Box title="Parser">
          {(data.parsers[0]?.states || []).map((s) => (
            <Node
              key={s.name}
              n={s.name}
              d={(s.extracts.length ? 'extract ' + s.extracts.join(', ') : '—') + '\n→ ' + s.next.join(' | ')}
            />
          ))}
        </Box>
        {(data.pipelines || []).map((pl) => (
          <div key={pl.name} className="flex gap-2">
            <Arrow />
            <Box title={pl.name.replace(/^My/, '') + ' — match-action'}>
              {!pl.tables.length && <div className="text-[11px] text-muted-foreground">jadval yo'q</div>}
              {pl.tables.map((t) => (
                <Node
                  key={t.name}
                  n={t.name + (t.size ? ` [${t.size}]` : '')}
                  d={'key: ' + (t.match.map((m) => `${m.field} (${m.type})`).join(', ') || '—')}
                  chips={t.actions}
                />
              ))}
            </Box>
          </div>
        ))}
        <Arrow />
        <Box title="Deparser">
          {(data.deparsers[0]?.order || []).map((x) => (
            <Node key={x} n={'emit ' + x} />
          ))}
        </Box>
      </div>
      {!!extra.length && <div className="text-[11px] text-muted-foreground">{extra.join('   ·   ')}</div>}
    </div>
  )
}
