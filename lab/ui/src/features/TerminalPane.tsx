import { useEffect, useRef, useState } from 'react'
import { Terminal as XTerm } from '@xterm/xterm'
import { FitAddon } from '@xterm/addon-fit'
import '@xterm/xterm/css/xterm.css'
import { Button } from '@/components/ui/button'
import { Select } from '@/components/ui/select'
import { wsUrl } from '@/lib/api'
import { useStore } from '@/lib/store'

export function TerminalPane({ name, active }: { name: string; active: boolean }) {
  const d = useStore((s) => s.project.devices[name])
  const shells = d.type === 'router'
    ? [['cisco', 'Cisco IOS CLI'], ['vtysh', 'vtysh (FRR CLI)'], ['bash', 'bash']]
    : d.type === 'switch'
    ? [['cisco', 'Cisco IOS CLI (IOS-XE)'], ['bash', 'bash']]
    : d.type === 'p4switch'
    ? [['cisco', 'Cisco IOS CLI'], ['cli', 'simple_switch_CLI'], ['bash', 'bash']]
    : d.type === 'ipphone'
    ? [['cisco', 'Cisco Unified Phone CLI'], ['bash', 'bash']]
    : [['cisco', 'Cisco IOS CLI'], ['default', 'bash']]
  const [shell, setShell] = useState(shells[0][0])
  const [state, setState] = useState('')
  const host = useRef<HTMLDivElement>(null)
  const term = useRef<XTerm>(), fit = useRef<FitAddon>(), ws = useRef<WebSocket>()
  const [gen, setGen] = useState(0)
  useEffect(() => {
    const dark = document.documentElement.classList.contains('dark')
    const t = new XTerm({
      fontFamily: 'JetBrains Mono, SFMono-Regular, Menlo, Consolas, monospace',
      fontSize: 13,
      cursorBlink: true,
      scrollback: 5000,
      theme: dark
        ? { background: '#09090b', foreground: '#e4e4e7', cursor: '#fafafa', selectionBackground: '#fafafa33' }
        : { background: '#fafafa', foreground: '#18181b', cursor: '#18181b', selectionBackground: '#18181b22' },
    })
    const f = new FitAddon()
    t.loadAddon(f)
    t.open(host.current!)
    term.current = t
    fit.current = f
    t.onData((data) => {
      if (ws.current?.readyState === 1) {
        if (shell === 'cisco') {
          ws.current.send(data)
        } else {
          ws.current.send(JSON.stringify({ t: 'in', d: data }))
        }
      }
    })
    const ro = new ResizeObserver(() => {
      try {
        f.fit()
        sendSize()
      } catch {
        /* yashirin */
      }
    })
    ro.observe(host.current!)
    return () => {
      ro.disconnect()
      t.dispose()
    }
  }, [shell])
  const sendSize = () => {
    const t = term.current
    if (ws.current?.readyState === 1 && t && shell !== 'cisco') {
      ws.current.send(JSON.stringify({ t: 'resize', cols: t.cols, rows: t.rows }))
    }
  }
  useEffect(() => {
    if (!useStore.getState().status.running && shell !== 'cisco') {
      setState('Tarmoq ishlamayapti — yuqoridagi "Ishga tushirish"')
    }
    ws.current?.close()
    term.current?.clear()
    const endpoint = shell === 'cisco' ? `/ws/device/${name}/cli` : `/ws/term/${name}?shell=${shell}`
    const s = new WebSocket(wsUrl(endpoint))
    s.binaryType = 'arraybuffer'
    s.onopen = () => {
      setState('ulangan')
      sendSize()
      term.current?.focus()
    }
    s.onmessage = (m) => term.current?.write(typeof m.data === 'string' ? m.data : new Uint8Array(m.data))
    s.onclose = () => setState('uzildi')
    ws.current = s
    return () => s.close()
  }, [name, shell, gen])
  useEffect(() => {
    if (active) {
      setTimeout(() => {
        try {
          fit.current?.fit()
        } catch {
          /* */
        }
        term.current?.focus()
      }, 30)
    }
  }, [active])
  return (
    <div className="flex min-h-0 flex-1 flex-col">
      <div className="flex items-center gap-2 border-b px-3 py-1.5 text-xs text-muted-foreground">
        Qobiq: <Select className="h-7 w-48" value={shell} onChange={setShell} options={shells.map(([v, l]) => ({ value: v, label: l }))} />
        <Button size="xs" variant="outline" onClick={() => setGen((g) => g + 1)}>
          Qayta ulash
        </Button>
        <span>{state}</span>
      </div>
      <div className="min-h-0 flex-1 bg-[#fafafa] p-2 dark:bg-[#09090b]" onClick={() => term.current?.focus()}>
        <div ref={host} className="h-full w-full" />
      </div>
    </div>
  )
}
