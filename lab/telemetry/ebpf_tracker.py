"""eBPF Tracker & Kernel Drop Monitor:
Yadro darajasida (Kernel level) paketlarning tushib qolishi (packet drop),
qayta yuborilishi (retransmission) va navbat (queue) tiqilinchini kuzatuvchi modul.
"""

from __future__ import annotations

from collections import OrderedDict
from dataclasses import dataclass, field
import os
import subprocess
import time
import threading
from typing import Any, Callable, Dict, List, Optional


@dataclass
class EBPFEvent:
    """Yadro darajasida ushlangan L4 hodisasi."""

    event_type: str  # tcp_drop, tcp_retransmit, tcp_probe, tcp_timeout
    src_ip: str
    src_port: int
    dst_ip: str
    dst_port: int
    timestamp: float = field(default_factory=time.time)
    drop_reason: Optional[str] = None
    cwnd: Optional[int] = None
    ssthresh: Optional[int] = None
    rtt_us: Optional[int] = None
    node: Optional[str] = None
    source: str = "manual"
    counter: Optional[str] = None
    count: int = 1

    def to_dict(self) -> Dict[str, Any]:
        return {
            "event_type": self.event_type,
            "src_ip": self.src_ip,
            "src_port": self.src_port,
            "dst_ip": self.dst_ip,
            "dst_port": self.dst_port,
            "timestamp": self.timestamp,
            "drop_reason": self.drop_reason,
            "cwnd": self.cwnd,
            "ssthresh": self.ssthresh,
            "rtt_us": self.rtt_us,
            "node": self.node,
            "source": self.source,
            "counter": self.counter,
            "count": self.count,
        }


class EBPFTracker:
    """eBPF tracepoints/kprobes va yadro paket tushishlarini kuzatuvchi sinf."""

    def __init__(self, driver=None, *, max_nodes: int = 1024):
        if type(max_nodes) is not int or max_nodes < 1:
            raise ValueError("max_nodes must be a positive integer")
        self.driver = driver
        self.ebpf_available = self._check_ebpf_support()
        self._callbacks: List[Callable[[EBPFEvent], None]] = []
        self._recent_events: List[EBPFEvent] = []
        self._max_history = 500
        self._lock = threading.RLock()
        self._max_nodes = max_nodes
        self._last_netstat: OrderedDict[str, tuple[Any, Dict[str, int]]] = OrderedDict()

    def register_callback(self, cb: Callable[[EBPFEvent], None]) -> None:
        """Yangi hodisa yuz berganda chaqiriluvchi tinglovchini (listener) ro'yxatga oladi."""
        with self._lock:
            self._callbacks.append(cb)

    def reset(self) -> None:
        """Forget counter baselines and event history; retain registered callbacks."""
        with self._lock:
            self._last_netstat.clear()
            self._recent_events.clear()

    def _emit(self, event: EBPFEvent) -> None:
        with self._lock:
            self._recent_events.append(event)
            if len(self._recent_events) > self._max_history:
                self._recent_events = self._recent_events[-self._max_history :]
            callbacks = list(self._callbacks)
        for cb in callbacks:
            try:
                cb(event)
            except Exception:
                pass

    def record_drop(
        self,
        src_ip: str,
        src_port: int,
        dst_ip: str,
        dst_port: int,
        reason: str = "KERNEL_DROP",
        ts: Optional[float] = None,
    ) -> EBPFEvent:
        """Paket tushib qolishini qo'lda yoki yadro drayveridan qayd qilish."""
        ev = EBPFEvent(
            event_type="tcp_drop",
            src_ip=src_ip,
            src_port=src_port,
            dst_ip=dst_ip,
            dst_port=dst_port,
            drop_reason=reason,
            timestamp=ts if ts is not None else time.time(),
        )
        self._emit(ev)
        return ev

    def record_retransmit(
        self,
        src_ip: str,
        src_port: int,
        dst_ip: str,
        dst_port: int,
        cwnd: Optional[int] = None,
        ts: Optional[float] = None,
    ) -> EBPFEvent:
        """Qayta yuborish hodisasini qayd qilish."""
        ev = EBPFEvent(
            event_type="tcp_retransmit",
            src_ip=src_ip,
            src_port=src_port,
            dst_ip=dst_ip,
            dst_port=dst_port,
            cwnd=cwnd,
            timestamp=ts if ts is not None else time.time(),
        )
        self._emit(ev)
        return ev

    @staticmethod
    def _check_ebpf_support() -> bool:
        if os.path.exists("/sys/kernel/debug/tracing") and os.access("/sys/kernel/debug/tracing", os.R_OK):
            try:
                r = subprocess.run(["which", "bpftool"], capture_output=True, text=True, timeout=1.0)
                if r.returncode == 0:
                    return True
            except Exception:
                pass
        return False

    def collect_kernel_drops(self, node_obj: Any = None, node_name: str = "host") -> List[Dict[str, Any]]:
        """Read namespace-wide TCP counter deltas, not individual eBPF packets.

        Each node has its own baseline. A new node object/PID, first observation
        or decreased counter establishes a fresh baseline. Missing fields preserve
        their last valid baseline. Unknown endpoints remain zero-valued.
        """
        netstat = self._read_netstat(node_obj)
        counters = {key: value for key, value in netstat.items()
                    if key in ("TCPTimeouts", "TCPFastRetrans") and type(value) is int and value >= 0}
        if not counters:
            return []  # Failed/partial reads must not replace counters with zero.
        pid = getattr(node_obj, "pid", None)
        identity = (id(node_obj), pid if type(pid) is int else None) if node_obj is not None else None
        events = []
        with self._lock:
            previous_identity, previous = self._last_netstat.get(node_name, (identity, {}))
            if previous_identity != identity:
                previous = {}
            for key, event_type in (("TCPTimeouts", "tcp_timeout"), ("TCPFastRetrans", "tcp_retransmit")):
                value = counters.get(key)
                if value is None or key not in previous or value <= previous[key]:
                    continue
                events.append(EBPFEvent(event_type=event_type, src_ip="0.0.0.0", src_port=0,
                                        dst_ip="0.0.0.0", dst_port=0, node=node_name,
                                        source="proc_netstat", counter=key, count=value - previous[key]))
            self._last_netstat[node_name] = (identity, {**previous, **counters})
            self._last_netstat.move_to_end(node_name)
            while len(self._last_netstat) > self._max_nodes:
                self._last_netstat.popitem(last=False)
        for event in events:
            self._emit(event)
        return [event.to_dict() for event in events]

    @staticmethod
    def _read_netstat(node_obj: Any = None) -> Dict[str, int]:
        content = ""
        try:
            if node_obj is not None:
                if not callable(getattr(node_obj, "cmd", None)):
                    return {}  # Never attribute this host's counters to a missing namespace.
                content = node_obj.cmd("cat /proc/net/netstat 2>/dev/null")
            elif os.path.exists("/proc/net/netstat"):
                with open("/proc/net/netstat", "r") as f:
                    content = f.read()
        except Exception:
            return {}

        if not isinstance(content, str):
            return {}
        res: Dict[str, int] = {}
        lines = content.strip().splitlines()
        for i in range(0, len(lines) - 1, 2):
            if lines[i].startswith("TcpExt:") and lines[i + 1].startswith("TcpExt:"):
                keys = lines[i].split()[1:]
                vals = lines[i + 1].split()[1:]
                for k, v in zip(keys, vals):
                    try:
                        res[k] = int(v)
                    except ValueError:
                        pass
        return res

    def get_recent_drops(self, limit: int = 50) -> List[Dict[str, Any]]:
        with self._lock:
            return [ev.to_dict() for ev in self._recent_events[-limit:]]
