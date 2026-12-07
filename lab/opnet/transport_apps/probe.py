"""Live TCP probe for the emulation engine: applies per-app TCP settings inside the
hosts' network namespaces and samples REAL per-connection state once per second.

Everything runs through ``mnexec -a <pid>`` (same mechanism as the rest of the emulation
engine).  ``run`` can be injected for tests.  No synthetic data: if ``ss`` is missing or
a command fails the probe records the error instead of inventing numbers.
"""
from __future__ import annotations

import subprocess
from typing import Any, Callable, Dict, List, Optional

from lab.opnet.transport_apps import tcp_config, tcp_stats


def _mnexec_runner(pid: int) -> Callable[[str], str]:
    def run(cmd: str) -> str:
        r = subprocess.run(["mnexec", "-a", str(pid), "sh", "-c", cmd], capture_output=True, text=True, timeout=15)
        return r.stdout
    return run


class TcpProbe:
    def __init__(self, apps: List[Dict[str, Any]], pid_of: Dict[str, int], log: Callable[[str], None] = lambda m: None,
                 runner: Optional[Callable[[str, str], str]] = None):
        """apps: scenario (expanded) apps; pid_of: device -> pid; runner(dev, cmd)->stdout (tests)."""
        self.log = log
        self.runner = runner or (lambda dev, cmd: _mnexec_runner(pid_of[dev])(cmd))
        self.pid_of = pid_of
        tcp_apps = [a for a in apps if a.get("type") == "tcp"]
        self.hosts = sorted({h for a in tcp_apps for h in (a.get("src"), a.get("dst")) if h and (runner or h in pid_of)})
        self.cfg_apps = [a for a in tcp_apps if a.get("tcp")]
        self.series = tcp_stats.ConnectionSeries()
        self.snmp_prev: Dict[str, Dict[str, int]] = {}
        self.node: Dict[str, List[Dict[str, Any]]] = {h: [] for h in self.hosts}
        self.applied: List[Dict[str, Any]] = []
        self.errors: List[str] = []

    @property
    def active(self) -> bool:
        return bool(self.hosts)

    def apply(self) -> None:
        seen = set()
        for a in self.cfg_apps:
            try:
                pl = tcp_config.plan(a["tcp"])
            except ValueError as e:
                self.errors.append(f"{a.get('id')}: {e}")
                continue
            for dev in (a["src"], a["dst"]):
                key = (dev, repr(sorted(pl.sysctls.items())), repr(sorted(pl.route_attrs.items())))
                if key in seen or not (pl.sysctls or pl.route_attrs):
                    continue
                seen.add(key)
                try:
                    res = tcp_config.apply_plan(lambda c, d=dev: self.runner(d, c), pl)
                    self.applied.append({"device": dev, "app": a.get("id"), **res, "iperf_args": pl.iperf_args, "notes": pl.notes})
                    if res["mismatch"]:
                        self.log(f"tcp config {dev}: kernel did not accept {res['mismatch']}")
                except Exception as e:  # noqa: BLE001
                    self.errors.append(f"{dev}: apply failed: {e}")

    def sample(self, t: float, dt: float = 1.0) -> None:
        for h in self.hosts:
            try:
                recs = tcp_stats.parse_ss(self.runner(h, "ss -tinO 2>/dev/null"))
                self.series.add(t, h, recs)
                cur = tcp_stats.parse_proc_snmp_tcp(self.runner(h, "cat /proc/net/snmp"))
                if cur:
                    row = tcp_stats.node_stats(self.snmp_prev.get(h), cur, dt)
                    self.snmp_prev[h] = cur
                    self.node[h].append({"t": t, **row})
            except Exception as e:  # noqa: BLE001
                if len(self.errors) < 20:
                    self.errors.append(f"sample {h} t={t}: {e}")

    def report(self) -> Dict[str, Any]:
        return {"source": "kernel (ss -tin, /proc/net/snmp)", "connections": self.series.summary(), "nodes": self.node,
                "applied_config": self.applied, "errors": self.errors, "unsupported": tcp_stats.UNSUPPORTED}
