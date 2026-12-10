"""Sub-second route-change timestamps for the emulation engine (`ip monitor route`).

The emulation loop reads each router's IPv4 table once per second, so convergence times were
quantized to ~1 s. `RouteMonitor` additionally runs `ip -4 monitor route` inside every router
namespace; each kernel route notification triggers an immediate re-read of that router's
/proc/<pid>/net/route and a RouteTracker update stamped with the wall clock at that moment.
The monitor only acts as a trigger (the table itself is still read from /proc, so the event
content is identical to the polled one); iproute2's own -ts text is NOT parsed because its
format differs between versions. Timestamp error = notification latency + one /proc read
(typically < 10 ms, not measured here). If `ip monitor` cannot start, polling continues and
resolution stays ~1 s (`mode` reports which).
"""

import threading
import time

MONITOR_ARGV = ["ip", "-4", "monitor", "route"]


def parse_monitor_line(line):
    """Classify one `ip monitor route` output line.

    -> "del" | "add" | None. Leading iproute2 timestamp decorations ("[2026-...]", "Timestamp: ...")
    are ignored; blank lines and timestamp-only lines give None. A line is a route notification
    when, after the decoration, it names a prefix (digit, "default", "unreachable", "blackhole"...)."""
    text = (line or "").strip()
    if not text or text.startswith("Timestamp:"):
        return None
    if text.startswith("["):
        end = text.find("]")
        text = text[end + 1:].strip() if end >= 0 else text
        if not text:
            return None
    first = text.split()[0]
    if first in ("Deleted", "delete"):
        return "del"
    if first in ("local", "broadcast", "multicast", "anycast"):
        return None            # local/broadcast table churn, not a forwarding change
    if first == "default" or first[0].isdigit() or first in ("unreachable", "blackhole", "prohibit", "throw"):
        return "add"
    return None


class RouteMonitor:
    """Thread-safe wrapper around a RouteTracker with optional `ip monitor` triggers."""

    def __init__(self, tracker, read_routes, clock=time.time):
        self.tracker = tracker
        self._read = read_routes          # callable(pid) -> set(route keys)
        self._clock = clock               # callable() -> seconds on the run's time base
        self._lock = threading.Lock()
        self.procs = []
        self.triggers = 0

    def poll(self, dev, pid):
        """Read the table and update the tracker atomically (stamp taken under the lock)."""
        with self._lock:
            self.tracker.update(self._clock(), dev, self._read(pid))

    def baseline(self, dev, pid, t=0):
        with self._lock:
            self.tracker.update(t, dev, self._read(pid))

    def attach(self, dev, pid, spawn, reader):
        """Start `ip monitor` for one router. `spawn(argv)` -> process, `reader(proc, fn)`.
        Returns True when started; any failure leaves polling in charge."""
        try:
            proc = spawn(["mnexec", "-a", str(pid)] + MONITOR_ARGV)

            def on_line(line, dev=dev, pid=pid):
                if parse_monitor_line(line) is not None:
                    self.triggers += 1
                    self.poll(dev, pid)
            reader(proc, on_line)
        except Exception:  # noqa: BLE001 - monitor is an optimisation, never fatal
            return False
        self.procs.append(proc)
        return True

    def summary(self):
        """{"mode": "ip-monitor" | "poll", "triggers": n}: ip-monitor only if every monitor was
        still alive at the end (a dead one means that router fell back to ~1 s polling)."""
        alive = bool(self.procs) and all(getattr(p, "poll", lambda: 1)() is None for p in self.procs)
        return {"mode": "ip-monitor" if alive else "poll", "triggers": self.triggers}
