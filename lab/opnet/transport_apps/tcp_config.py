"""OPNET "TCP Parameters" -> real Linux TCP knobs.

OPNET's TCP model (tcp_conn_v3) is a simulated stack; NetLab runs the real Linux stack,
so every OPNET parameter is mapped to the closest REAL knob and the mapping fidelity is
stated per parameter (``exact`` | ``approx`` | ``fixed`` | ``unsupported``).

Three kinds of knobs (all real, none emulated):
  * per-flow iperf3 flags   (-C congestion algorithm, -w window, -M MSS, -N no-delay)
  * per-namespace sysctls   (net.ipv4.tcp_*)             -> ``Plan.sysctls``
  * per-route attributes    (initcwnd, initrwnd, rto_min, quickack) -> ``Plan.route_attrs``

``plan()`` is pure (no I/O, testable).  ``apply_plan(run, plan)`` executes it through a
``run(cmd:str)->str`` callable (e.g. ``lambda c: node.cmd(c)``) and reads every value back.
"""
from __future__ import annotations

import re
import shlex
from dataclasses import dataclass, field
from typing import Any, Callable, Dict, List, Optional

# OPNET TCP flavour -> Linux congestion_control module.  Linux "reno" IS NewReno
# (RFC 6582 style recovery) once SACK is on, so both OPNET flavours map to it.
VARIANTS: Dict[str, Dict[str, str]] = {
    "reno": {"cc": "reno", "fidelity": "approx", "note": "Linux reno = NewReno recovery (+SACK); no pure-Reno (no-SACK, dupack-only) unless sack=false"},
    "newreno": {"cc": "reno", "fidelity": "exact", "note": "Linux reno module implements NewReno (RFC 6582)"},
    "cubic": {"cc": "cubic", "fidelity": "exact", "note": "Linux default; not in OPNET 14.5"},
    "bbr": {"cc": "bbr", "fidelity": "exact", "note": "needs tcp_bbr module (modprobe tcp_bbr); not in OPNET 14.5"},
    "vegas": {"cc": "vegas", "fidelity": "exact", "note": "OPNET has a Vegas-like flavour"},
    "westwood": {"cc": "westwood", "fidelity": "exact", "note": ""},
    "htcp": {"cc": "htcp", "fidelity": "exact", "note": ""},
    "highspeed": {"cc": "highspeed", "fidelity": "exact", "note": "HighSpeed TCP (RFC 3649)"},
}
BOOL = (True, False)
DELAYED_ACK = ("segment", "clock", "disabled")
MAX_BUF = 1 << 30

# OPNET parameter -> (status, linux knob, note).  Used by the docs/catalog endpoint and tests.
PARAM_MAP: Dict[str, Dict[str, str]] = {
    "Maximum Segment Size": {"fidelity": "exact", "knob": "iperf3 -M", "note": "per flow"},
    "Receive Buffer (bytes)": {"fidelity": "exact", "knob": "net.ipv4.tcp_rmem + iperf3 -w", "note": ""},
    "Send buffer": {"fidelity": "exact", "knob": "net.ipv4.tcp_wmem", "note": "OPNET has no send-buffer attribute"},
    "Receive Buffer Adjustment": {"fidelity": "approx", "knob": "net.ipv4.tcp_moderate_rcvbuf", "note": "Linux DRS autotuning"},
    "Delayed ACK Mechanism": {"fidelity": "approx", "knob": "route quickack", "note": "disabled -> quickack 1; segment/clock both = Linux ATO (<=200 ms, fixed)"},
    "Maximum ACK Delay": {"fidelity": "fixed", "knob": "-", "note": "TCP_DELACK_MAX=200 ms compiled into kernel"},
    "Slow-Start Initial Count": {"fidelity": "exact", "knob": "route initcwnd", "note": "segments"},
    "Fast Retransmit": {"fidelity": "approx", "knob": "net.ipv4.tcp_reordering", "note": "cannot be switched off; large dupthresh approximates 'disabled'"},
    "Fast Recovery": {"fidelity": "approx", "knob": "congestion module (reno/newreno)", "note": "Linux always uses PRR/NewReno-style recovery"},
    "Window Scaling": {"fidelity": "exact", "knob": "net.ipv4.tcp_window_scaling", "note": ""},
    "Selective ACK (SACK)": {"fidelity": "exact", "knob": "net.ipv4.tcp_sack", "note": ""},
    "Nagle's Algorithm": {"fidelity": "exact", "knob": "iperf3 -N (TCP_NODELAY)", "note": "per flow"},
    "Karn's Algorithm": {"fidelity": "fixed", "knob": "-", "note": "always on in Linux"},
    "Initial RTO": {"fidelity": "fixed", "knob": "-", "note": "TCP_TIMEOUT_INIT = 1 s compiled in (RFC 6298)"},
    "Minimum RTO": {"fidelity": "exact", "knob": "route rto_min", "note": "default 200 ms"},
    "Maximum RTO": {"fidelity": "fixed", "knob": "-", "note": "TCP_RTO_MAX = 120 s compiled in (old kernels)"},
    "RTT Gain / Deviation Gain / Deviation Coefficient": {"fidelity": "fixed", "knob": "-", "note": "RFC 6298 constants (1/8, 1/4, 4) compiled in"},
    "Persistence Timeout": {"fidelity": "fixed", "knob": "-", "note": "backoff of RTO, not configurable"},
    "ECN": {"fidelity": "exact", "knob": "net.ipv4.tcp_ecn", "note": ""},
    "Timestamps": {"fidelity": "exact", "knob": "net.ipv4.tcp_timestamps", "note": ""},
}

# user-facing config key -> (type, bounds)
KEYS = ("variant", "mss", "rcv_buffer", "snd_buffer", "window", "window_scaling", "sack", "timestamps", "nagle",
        "init_cwnd", "init_rwnd", "rto_min_ms", "delayed_ack", "ecn", "rcvbuf_autotune", "fast_retransmit_dupthresh",
        "no_metrics_save")


def _int(cfg, key, lo, hi, errs):
    v = cfg.get(key)
    if v is None or v == "":
        return None
    if isinstance(v, bool) or not isinstance(v, (int, float)) or v != int(v) or not lo <= int(v) <= hi:
        errs.append(f"tcp.{key}: integer {lo}..{hi}")
        return None
    return int(v)


def validate(cfg: Any) -> List[str]:
    if cfg is None:
        return []
    if not isinstance(cfg, dict):
        return ["tcp: object"]
    errs: List[str] = []
    for k in cfg:
        if k not in KEYS:
            errs.append(f"tcp.{k}: unknown key (allowed: {', '.join(KEYS)})")
    v = cfg.get("variant")
    if v is not None and (not isinstance(v, str) or v.lower() not in VARIANTS):
        errs.append(f"tcp.variant: one of {tuple(VARIANTS)}")
    _int(cfg, "mss", 88, 65495, errs)
    _int(cfg, "rcv_buffer", 2048, MAX_BUF, errs)
    _int(cfg, "snd_buffer", 2048, MAX_BUF, errs)
    _int(cfg, "window", 2048, MAX_BUF, errs)
    _int(cfg, "init_cwnd", 1, 1000, errs)
    _int(cfg, "init_rwnd", 1, 1000, errs)
    _int(cfg, "rto_min_ms", 1, 60000, errs)
    _int(cfg, "fast_retransmit_dupthresh", 1, 300, errs)
    for k in ("window_scaling", "sack", "timestamps", "nagle", "rcvbuf_autotune", "no_metrics_save", "ecn"):
        if cfg.get(k) is not None and not isinstance(cfg[k], bool):
            errs.append(f"tcp.{k}: boolean")
    if cfg.get("delayed_ack") is not None and cfg["delayed_ack"] not in DELAYED_ACK:
        errs.append(f"tcp.delayed_ack: one of {DELAYED_ACK}")
    return errs


@dataclass
class Plan:
    variant: Optional[str] = None
    sysctls: Dict[str, str] = field(default_factory=dict)
    route_attrs: Dict[str, str] = field(default_factory=dict)
    iperf_args: List[str] = field(default_factory=list)
    notes: List[str] = field(default_factory=list)       # fidelity caveats for this specific config

    def to_dict(self) -> Dict[str, Any]:
        return {"variant": self.variant, "sysctls": dict(self.sysctls), "route_attrs": dict(self.route_attrs),
                "iperf_args": list(self.iperf_args), "notes": list(self.notes), "source": "kernel"}


def plan(cfg: Optional[Dict[str, Any]]) -> Plan:
    errs = validate(cfg or {})
    if errs:
        raise ValueError("; ".join(errs))
    cfg = dict(cfg or {})
    p = Plan()
    var = (cfg.get("variant") or "").lower() or None
    if var:
        info = VARIANTS[var]
        p.variant = var
        p.iperf_args += ["-C", info["cc"]]
        p.sysctls["net.ipv4.tcp_congestion_control"] = info["cc"]
        if info["note"] and info["fidelity"] != "exact":
            p.notes.append(f"{var}: {info['note']}")
        if var == "reno" and cfg.get("sack") is None:
            p.notes.append("reno: pass sack=false for dup-ACK-only classic Reno")
    if cfg.get("mss"):
        p.iperf_args += ["-M", str(int(cfg["mss"]))]
    win = cfg.get("window") or cfg.get("rcv_buffer")
    if win:
        p.iperf_args += ["-w", str(int(win))]
    if cfg.get("rcv_buffer"):
        rb = int(cfg["rcv_buffer"])
        p.sysctls["net.ipv4.tcp_rmem"] = f"4096 {rb} {max(rb, 6291456)}"
        p.sysctls["net.core.rmem_max"] = str(max(rb, 6291456))
    if cfg.get("snd_buffer"):
        sb = int(cfg["snd_buffer"])
        p.sysctls["net.ipv4.tcp_wmem"] = f"4096 {sb} {max(sb, 4194304)}"
        p.sysctls["net.core.wmem_max"] = str(max(sb, 4194304))
    for key, sysctl in (("window_scaling", "tcp_window_scaling"), ("sack", "tcp_sack"), ("timestamps", "tcp_timestamps"),
                        ("ecn", "tcp_ecn"), ("rcvbuf_autotune", "tcp_moderate_rcvbuf"),
                        ("no_metrics_save", "tcp_no_metrics_save")):
        if cfg.get(key) is not None:
            p.sysctls[f"net.ipv4.{sysctl}"] = "1" if cfg[key] else "0"
    if cfg.get("fast_retransmit_dupthresh") is not None:
        p.sysctls["net.ipv4.tcp_reordering"] = str(int(cfg["fast_retransmit_dupthresh"]))
        p.notes.append("fast_retransmit_dupthresh: Linux tcp_reordering is the initial dupthresh; RACK/adaptive reordering may override")
    if cfg.get("nagle") is False:
        p.iperf_args.append("-N")
    if cfg.get("init_cwnd"):
        p.route_attrs["initcwnd"] = str(int(cfg["init_cwnd"]))
    if cfg.get("init_rwnd"):
        p.route_attrs["initrwnd"] = str(int(cfg["init_rwnd"]))
    if cfg.get("rto_min_ms"):
        p.route_attrs["rto_min"] = f"{int(cfg['rto_min_ms'])}ms"
    if cfg.get("delayed_ack") == "disabled":
        p.route_attrs["quickack"] = "1"
    elif cfg.get("delayed_ack") in ("segment", "clock"):
        p.notes.append("delayed_ack segment/clock: Linux ATO is adaptive (max 200 ms); no knob")
    return p


def iperf_args(cfg: Optional[Dict[str, Any]]) -> List[str]:
    """Per-flow iperf3 client flags only (safe, no root, no global state)."""
    return plan(cfg).iperf_args


_SYSCTL_RE = re.compile(r"^net\.[a-z0-9_.]+$")


def _default_route_cmd(attrs: Dict[str, str]) -> str:
    tail = " ".join(f"{k} {shlex.quote(v)}" for k, v in attrs.items())
    return f"r=$(ip route show default | head -1); [ -n \"$r\" ] && ip route change $r {tail}"


def apply_plan(run: Callable[[str], str], p: Plan, restore_from: Optional[Dict[str, str]] = None) -> Dict[str, Any]:
    """Apply sysctls + route attrs through ``run`` and read every sysctl back.

    Returns {"previous": {sysctl: old}, "applied": {...}, "readback": {...}, "mismatch": [...]}.
    Pass ``previous`` to a second call's ``restore_from`` (build a Plan from it) to undo.
    """
    prev, readback, mismatch = {}, {}, []
    for k, v in p.sysctls.items():
        if not _SYSCTL_RE.match(k):
            raise ValueError(f"bad sysctl name {k!r}")
        prev[k] = (run(f"sysctl -n {k} 2>/dev/null") or "").strip()
        if k == "net.ipv4.tcp_congestion_control":
            avail = (run("cat /proc/sys/net/ipv4/tcp_available_congestion_control") or "").split()
            if v not in avail:
                run(f"modprobe tcp_{v} 2>/dev/null")
        run(f"sysctl -w {k}={shlex.quote(v)} 2>&1")
        readback[k] = " ".join((run(f"sysctl -n {k}") or "").split())
        if readback[k] != " ".join(v.split()):
            mismatch.append({"sysctl": k, "wanted": v, "got": readback[k]})
    route_out = ""
    if p.route_attrs:
        route_out = (run(_default_route_cmd(p.route_attrs)) or "").strip()
    return {"previous": prev, "applied": dict(p.sysctls), "route_attrs": dict(p.route_attrs), "readback": readback,
            "mismatch": mismatch, "route_output": route_out, "source": "kernel"}


def restore(run: Callable[[str], str], previous: Dict[str, str]) -> None:
    for k, v in previous.items():
        if v and _SYSCTL_RE.match(k):
            run(f"sysctl -w {k}={shlex.quote(v)}")


def catalog() -> Dict[str, Any]:
    return {"variants": VARIANTS, "parameters": PARAM_MAP, "keys": list(KEYS)}
