"""OPNET application layer -> real traffic (iperf3 TCP/UDP primitives).

OPNET concept            -> NetLab scenario app ``type``
-------------------------------------------------------------------------------
Application Config:
  Email                  -> ``email``        (send/receive mail transfers, real TCP)
  Database               -> ``database``     (query up + response down, real TCP)
  Remote Login / Telnet  -> ``telnet``       (low-rate bidirectional TCP, rate-approximated)
  Voice (G.711/G.723/    -> ``voice``        (RTP-sized UDP both ways; MOS by ITU-T G.107, analytic)
         G.726/G.728/G.729/GSM)
  Video Conferencing     -> ``vconf``        (constant-frame-rate UDP both ways)
  Custom Application     -> ``custom``       (Task Config: ordered phases of request/response transfers)
Profile Config           -> ``profile``      (applications with Operation Mode, Start Offset, Duration,
                                              Repeatability; deployed on the app's src (client) / dst (server))
Demand / traffic matrix  -> ``demand``       (explicit src->dst rate, optional time profile table, scaling)
                            ``matrix_apps()``(full/partial mesh from a {src:{dst:bps}} matrix)
Background traffic       -> ``background``   (a ``demand`` marked as load; REAL iperf3 traffic, not OPNET's
                                              analytic background model -- it consumes real queue/links)

Fidelity notes (honest):
  * Transfers are scheduled OPEN-LOOP at their nominal times (OPNET's next request waits for the
    previous response).  Response times are measured from the real transfer completion.
  * OPNET draws inter-arrival times from PDFs.  Default here is ``constant``; ``exponential`` uses a
    seeded ``random.Random`` ONLY to place workload start times (reproducible); it never produces results.
  * Preset names mirror OPNET's Application Config presets; the byte counts/intervals are NetLab
    defaults, not values extracted from OPNET.
  * Talk-spurt/silence modelling of voice is not done: constant-rate RTP-sized UDP (worst case).
"""
from __future__ import annotations

import copy
import random
from typing import Any, Dict, List, Optional, Tuple

from lab.opnet.transport_apps import g107, tcp_config

OPNET_TYPES = ("voice", "email", "database", "telnet", "vconf", "custom", "profile", "demand", "background")
MAX_TRANSFERS = 60            # per application (each is one iperf3 process in the emulation engine)
MAX_PROFILE_APPS = 16
OPERATION_MODES = ("simultaneous", "serial_ordered", "serial_random")
APP_KINDS = ("http", "ftp", "email", "database", "telnet", "voice", "vconf", "custom")

PRESETS: Dict[str, Dict[str, Any]] = {
    "web_browsing_light": {"type": "http", "page": "100KB", "think": 30},
    "web_browsing_heavy": {"type": "http", "page": "1MB", "think": 10},
    "ftp_light": {"type": "ftp", "file": "1MB", "interval": 60},
    "ftp_heavy": {"type": "ftp", "file": "10MB", "interval": 20},
    "email_light": {"type": "email", "send_bytes": 2000, "receive_bytes": 4000, "interval": 60},
    "email_heavy": {"type": "email", "send_bytes": 20000, "receive_bytes": 50000, "interval": 15},
    "database_light": {"type": "database", "query_bytes": 200, "response_bytes": 2000, "interval": 10},
    "database_heavy": {"type": "database", "query_bytes": 500, "response_bytes": 50000, "interval": 2},
    "telnet_light": {"type": "telnet", "command_bytes": 40, "response_bytes": 200, "interval": 5},
    "telnet_heavy": {"type": "telnet", "command_bytes": 100, "response_bytes": 1000, "interval": 1},
    "video_conf_light": {"type": "vconf", "fps": 10, "frame_bytes": 4000},
    "video_conf_heavy": {"type": "vconf", "fps": 30, "frame_bytes": 8000},
    "voip_pcm": {"type": "voice", "codec": "g711"},
    "voip_gsm": {"type": "voice", "codec": "gsm"},
    "low_quality_speech": {"type": "voice", "codec": "g723"},
}
DEFAULTS = {
    "http": {"page": "500KB", "think": 5},
    "ftp": {"file": "10MB", "interval": 30},
    "email": {"send_bytes": 2000, "receive_bytes": 4000, "interval": 30},
    "database": {"query_bytes": 200, "response_bytes": 4000, "interval": 5},
    "telnet": {"command_bytes": 64, "response_bytes": 256, "interval": 2},
    "vconf": {"fps": 15, "frame_bytes": 5000},
    "voice": {"codec": "g711"},
}


def _bytes(v):
    from lab.apps import parse_bytes
    return parse_bytes(v)


def _num(v, name, lo=0.0, hi=1e9, strict=False):
    from lab.validation_numbers import number
    x = number(v, name)
    if x < lo or x > hi or (strict and x <= lo):
        raise ValueError(f"{name}: {lo}..{hi} oralig'ida bo'lsin")
    return x


def resolve(spec: Dict[str, Any]) -> Dict[str, Any]:
    """Apply ``preset`` then type defaults.  Explicit fields win over the preset."""
    s = dict(spec)
    pn = s.get("preset")
    if pn:
        if pn not in PRESETS:
            raise ValueError(f"preset {tuple(PRESETS)} dan biri bo'lsin")
        s = {**PRESETS[pn], **{k: v for k, v in s.items() if k != "preset"}}
    t = s.get("type")
    s = {**DEFAULTS.get(t, {}), **s}
    return s


def validate_spec(spec: Dict[str, Any], dur: float, nested: bool = False) -> List[str]:
    errs: List[str] = []
    try:
        s = resolve(spec)
        t = s.get("type")
        if nested and t not in APP_KINDS:
            return [f"application type {APP_KINDS} dan biri bo'lsin"]
        if t == "http":
            _bytes(s.get("page")); _num(s.get("think"), "think", 0, 1e6, True)
        elif t == "ftp":
            _bytes(s.get("file")); _num(s.get("interval", 30), "interval", 0, 1e6, True)
        elif t == "email":
            _bytes(s["send_bytes"]); _bytes(s["receive_bytes"]); _num(s["interval"], "interval", 0, 1e6, True)
        elif t == "database":
            _bytes(s["query_bytes"]); _bytes(s["response_bytes"]); _num(s["interval"], "interval", 0, 1e6, True)
        elif t == "telnet":
            _bytes(s["command_bytes"]); _bytes(s["response_bytes"]); _num(s["interval"], "interval", 0, 1e6, True)
        elif t == "vconf":
            _num(s["fps"], "fps", 0, 120, True); _bytes(s["frame_bytes"])
        elif t == "voice":
            g107.codec_key(s.get("codec")); g107.packetization(s.get("codec"), s.get("frames_per_packet"))
        elif t == "custom":
            tasks = s.get("tasks")
            if not isinstance(tasks, list) or not tasks:
                raise ValueError("custom: tasks (list of {phases:[...]}) kerak")
            for ti, task in enumerate(tasks):
                phases = task.get("phases") if isinstance(task, dict) else None
                if not isinstance(phases, list) or not phases:
                    raise ValueError(f"custom.tasks[{ti}]: phases kerak")
                for ph in phases:
                    if not isinstance(ph, dict) or ph.get("direction", "request") not in ("request", "response"):
                        raise ValueError("phase.direction: request | response")
                    _bytes(ph.get("bytes")); _num(ph.get("delay", 0), "phase.delay", 0, 1e6)
        elif t == "profile":
            if nested:
                raise ValueError("profile ichida profile bo'lmaydi")
            apps = s.get("applications")
            if not isinstance(apps, list) or not apps or len(apps) > MAX_PROFILE_APPS:
                raise ValueError(f"profile.applications: 1..{MAX_PROFILE_APPS} ta ilova")
            if s.get("mode", "simultaneous") not in OPERATION_MODES:
                raise ValueError(f"profile.mode: {OPERATION_MODES}")
            _num(s.get("repetition", 0), "repetition", 0, 1e6)
            for ap in apps:
                if not isinstance(ap, dict):
                    raise ValueError("profile.applications[]: object")
                errs += validate_spec(ap, dur, nested=True)
                _num(ap.get("offset", 0), "offset", 0, 1e6)
                if ap.get("duration") is not None:
                    _num(ap["duration"], "duration", 0, 1e6, True)
        elif t in ("demand", "background"):
            _demand_rate(s)
            if s.get("transport", "udp") not in ("udp", "tcp"):
                raise ValueError("transport: udp | tcp")
            _num(s.get("scale", 1.0), "scale", 0, 1e4, True)
            for row in s.get("table") or []:
                _num(row.get("t"), "table.t", 0, 1e6); _demand_rate({"rate": row.get("bps")})
        if s.get("sla") is not None and not isinstance(s["sla"], dict):
            raise ValueError("sla: object")
        errs += ["tcp." + e[4:] if e.startswith("tcp.") else e for e in tcp_config.validate(s.get("tcp"))]
    except (ValueError, KeyError, TypeError) as e:
        errs.append(str(e))
    return errs


def _demand_rate(s) -> float:
    from lab.model import parse_rate
    r = s.get("rate", s.get("bps"))
    if r is None or r == "":
        raise ValueError("demand: rate kerak (masalan 2Mbps)")
    v = parse_rate(r) if isinstance(r, str) else float(r)
    if v < 1:
        raise ValueError("rate >= 1 bit/s bo'lsin")
    return v


def _fmt_rate(bps: float) -> str:
    return f"{bps / 1e6:.6f}Mbps" if bps >= 1e6 else f"{bps / 1e3:.4f}kbps" if bps >= 1e3 else f"{bps:.0f}bps"


def _times(s, st, sp, interval, rng, key="interval") -> List[float]:
    """Nominal request start times in [st, sp)."""
    out, t = [], st
    dist = s.get("interarrival_dist", "constant")
    while t < sp - 1e-9 and len(out) < MAX_TRANSFERS:
        out.append(round(t, 3))
        t += rng.expovariate(1.0 / interval) if dist == "exponential" else interval
    return out


class _B:
    """Builder context for one (possibly nested) application instance."""

    def __init__(self, top: Dict[str, Any], aid: str, src: str, dst: str, st: float, sp: float, prefix: str, sub: str):
        self.top, self.aid, self.src, self.dst, self.st, self.sp, self.prefix, self.sub = top, aid, src, dst, st, sp, prefix, sub
        self.out: List[Dict[str, Any]] = []
        self.n = 0
        self.rng = random.Random(f"{top.get('seed', 0)}:{aid}")

    def common(self, spec):
        c = {}
        for k in ("dscp", "dport", "tcp"):
            v = spec.get(k, self.top.get(k))
            if v not in (None, ""):
                c[k] = int(v) if k != "tcp" else copy.deepcopy(v)
        return c

    def tcp(self, spec, src, dst, nbytes, start, role, rate=None, stop=None):
        self.n += 1
        d = {"id": f"{self.prefix}.{role}{self.n}", "type": "tcp", "src": src, "dst": dst, "bytes": int(nbytes),
             "start": round(start, 3), "stop": self.sp if stop is None else stop, "group": self.aid,
             "role": f"{self.sub}/{role}", "label": f"{self.top.get('label') or self.aid} {self.sub} {role}", **self.common(spec)}
        if rate:
            d["rate"] = _fmt_rate(rate)
            d.pop("bytes")
        self.out.append(d)

    def udp(self, spec, src, dst, bps, size, start, stop, role):
        self.n += 1
        self.out.append({"id": f"{self.prefix}.{role}{self.n}", "type": "udp", "src": src, "dst": dst,
                         "rate": _fmt_rate(bps), "size": int(size), "start": round(start, 3), "stop": round(stop, 3),
                         "group": self.aid, "role": f"{self.sub}/{role}",
                         "label": f"{self.top.get('label') or self.aid} {self.sub} {role}", **self.common(spec)})


def _build(kind: str, spec: Dict[str, Any], b: _B, st: float, sp: float) -> None:
    s = resolve({"type": kind, **spec})
    c, srv = b.src, b.dst
    if kind in ("http", "ftp"):
        key = "page" if kind == "http" else "file"
        nbytes = _bytes(s[key])
        iv = float(s["think"] if kind == "http" else s.get("interval", 30))
        if kind == "ftp" and s.get("direction", "download") == "upload":
            frm, to = c, srv
        else:
            frm, to = srv, c
        for t0 in _times(s, st, sp, iv, b.rng):
            b.tcp(s, frm, to, nbytes, t0, "page" if kind == "http" else "xfer")
    elif kind == "email":
        for t0 in _times(s, st, sp, float(s["interval"]), b.rng):
            b.tcp(s, c, srv, _bytes(s["send_bytes"]), t0, "send")
            b.tcp(s, srv, c, _bytes(s["receive_bytes"]), t0 + float(s.get("receive_offset", 0.5)), "receive")
    elif kind == "database":
        for t0 in _times(s, st, sp, float(s["interval"]), b.rng):
            b.tcp(s, c, srv, _bytes(s["query_bytes"]), t0, "query")
            b.tcp(s, srv, c, _bytes(s["response_bytes"]), t0 + float(s.get("response_offset", 0.05)), "response")
    elif kind == "telnet":
        iv = float(s["interval"])
        b.tcp(s, c, srv, 0, st, "keystrokes", rate=max(_bytes(s["command_bytes"]) * 8 / iv, 1.0), stop=sp)
        b.tcp(s, srv, c, 0, st, "echo", rate=max(_bytes(s["response_bytes"]) * 8 / iv, 1.0), stop=sp)
    elif kind == "vconf":
        bps = float(s["fps"]) * _bytes(s["frame_bytes"]) * 8
        size = min(_bytes(s["frame_bytes"]), int(s.get("packet_bytes", 1200)))
        b.udp(s, c, srv, bps, size, st, sp, "up")
        b.udp(s, srv, c, bps, size, st, sp, "down")
    elif kind == "voice":
        pk = g107.packetization(s.get("codec"), s.get("frames_per_packet"))
        dscp = {"dscp": 46, **s} if s.get("dscp") in (None, "") and b.top.get("dscp") in (None, "") else s
        b.udp(dscp, c, srv, pk["udp_payload_bps"], pk["udp_payload_bytes"], st, sp, "up")
        b.udp(dscp, srv, c, pk["udp_payload_bps"], pk["udp_payload_bytes"], st, sp, "down")
    elif kind == "custom":
        t = st
        reps = 0
        while t < sp - 1e-9 and len(b.out) < MAX_TRANSFERS and reps < MAX_TRANSFERS:
            for task in s["tasks"]:
                for ph in task["phases"]:
                    if t >= sp or len(b.out) >= MAX_TRANSFERS:
                        break
                    frm, to = (c, srv) if ph.get("direction", "request") == "request" else (srv, c)
                    b.tcp(s, frm, to, _bytes(ph["bytes"]), t, ph.get("name", ph.get("direction", "request")))
                    t += float(ph.get("delay", 0))
            reps += 1
            t += float(s.get("repeat_gap", 0)) or max(float(s.get("repeat_every", 0)), 1.0)
            if not s.get("repeat", False):
                break
    else:
        raise ValueError(f"unknown application {kind}")


def _demand(a: Dict[str, Any], aid: str, st: float, sp: float, bg: bool) -> List[Dict[str, Any]]:
    s = resolve(a)
    scale = float(s.get("scale", 1.0))
    tcp = s.get("transport", "udp") == "tcp"
    size = int(s.get("size", 1000))
    rows = sorted(s.get("table") or [], key=lambda r: float(r["t"]))
    if rows:
        segs = []
        for i, r in enumerate(rows):
            t0 = max(st, st + float(r["t"]))
            t1 = min(sp, st + float(rows[i + 1]["t"])) if i + 1 < len(rows) else sp
            if t1 > t0:
                segs.append((t0, t1, _demand_rate({"rate": r["bps"]}) * scale))
    else:
        segs = [(st, sp, _demand_rate(s) * scale)]
    out = []
    for i, (t0, t1, bps) in enumerate(segs[:MAX_TRANSFERS], 1):
        if bps <= 0:
            continue
        d = {"id": f"{aid}.d{i}", "type": "tcp" if tcp else "udp", "src": a["src"], "dst": a["dst"], "rate": _fmt_rate(bps),
             "start": round(t0, 3), "stop": round(t1, 3), "group": aid, "role": ("background" if bg else "demand") + "/load",
             "label": f"{a.get('label') or aid} {'background' if bg else 'demand'}"}
        if not tcp:
            d["size"] = size
        for k in ("dscp", "dport", "tcp"):
            if a.get(k) not in (None, ""):
                d[k] = a[k]
        out.append(d)
    return out


def _sub_name(ap: Dict[str, Any], idx: int) -> str:
    return str(ap.get("name") or ap.get("preset") or f"{ap.get('type')}{idx + 1}")


def expand_app(a: Dict[str, Any], aid: str, dur: float) -> List[Dict[str, Any]]:
    """One OPNET-type application -> native udp/tcp primitives (deterministic)."""
    t = a["type"]
    st, sp = float(a.get("start", 1)), min(float(a.get("stop", dur)), dur)
    if t in ("demand", "background"):
        return _demand(a, aid, st, sp, t == "background")
    if t != "profile":
        b = _B(a, aid, a["src"], a["dst"], st, sp, aid, t)
        _build(t, {k: v for k, v in a.items() if k not in ("id", "type", "src", "dst", "start", "stop", "label")}, b, st, sp)
        return b.out
    s = resolve(a)
    mode, rep = s.get("mode", "simultaneous"), float(s.get("repetition", 0) or 0)
    apps = list(s["applications"])
    outs: List[Dict[str, Any]] = []
    cycle = 0
    t0 = st
    while t0 < sp - 1e-9 and cycle < 24:
        order = list(range(len(apps)))
        if mode == "serial_random":
            random.Random(f"{a.get('seed', 0)}:{aid}:{cycle}").shuffle(order)
        cursor = t0
        for idx in order:
            ap = apps[idx]
            name = _sub_name(ap, idx)
            off = float(ap.get("offset", 0))
            start = t0 + off if mode == "simultaneous" else cursor + off
            dur_ap = ap.get("duration")
            if dur_ap is None:
                dur_ap = (sp - start) if mode == "simultaneous" else max((sp - cursor) / len(apps), 0.001)
            stop = min(start + float(dur_ap), sp, t0 + rep if rep else sp)
            if start < stop - 1e-9:
                b = _B(a, aid, a["src"], a["dst"], start, stop, f"{aid}.{name}c{cycle}", name)
                _build(resolve(ap).get("type"), {k: v for k, v in ap.items() if k not in ("name", "offset", "duration")},
                       b, start, stop)
                outs += b.out
            if mode != "simultaneous":
                cursor = start + float(dur_ap)
        if not rep:
            break
        t0 += rep
        cycle += 1
    return outs


def matrix_apps(matrix: Dict[str, Dict[str, Any]], start: float = 1, stop: Optional[float] = None, scale: float = 1.0,
                transport: str = "udp", prefix: str = "dm", background: bool = False, dscp: Optional[int] = None) -> List[Dict[str, Any]]:
    """OPNET traffic matrix {src:{dst: bps|'2Mbps'}} -> list of ``demand``/``background`` scenario apps."""
    apps = []
    for s_, row in matrix.items():
        for d_, bps in row.items():
            if s_ == d_ or bps in (None, 0, "0"):
                continue
            a = {"id": f"{prefix}-{s_}-{d_}", "type": "background" if background else "demand", "src": s_, "dst": d_,
                 "rate": bps if isinstance(bps, str) else _fmt_rate(float(bps)), "scale": scale, "transport": transport,
                 "start": start}
            if stop is not None:
                a["stop"] = stop
            if dscp is not None:
                a["dscp"] = dscp
            apps.append(a)
    return apps


# ----------------------------------------------------------------------------- results

def _sla_check(sla: Optional[Dict[str, Any]], sm: Dict[str, Any]) -> Optional[Dict[str, Any]]:
    if not sla:
        return None
    rules = [("max_response_s", "avg_response_s", "<="), ("max_delay_ms", "avg_delay_ms", "<="), ("max_loss_pct", "loss_pct", "<="),
             ("max_jitter_ms", "avg_jitter_ms", "<="), ("min_mos", "mos", ">="), ("min_throughput_bps", "avg_thr_bps", ">=")]
    viol, checked = [], 0
    for rk, mk, op in rules:
        if sla.get(rk) is None or sm.get(mk) is None:
            continue
        checked += 1
        ok = sm[mk] <= float(sla[rk]) if op == "<=" else sm[mk] >= float(sla[rk])
        if not ok:
            viol.append({"rule": rk, "limit": sla[rk], "measured": sm[mk]})
    return {"checked": checked, "met": not viol and checked > 0, "violations": viol, "source": "evaluated on measured values"}


def postprocess(res: Dict[str, Any], sc: Dict[str, Any]) -> Dict[str, Any]:
    """Add per-application OPNET statistics to ``res['apps']`` / ``res['flows'][aid]``.

    Measured: response times (real transfer completion), throughput, loss, jitter, delay.
    Analytic: voice R/MOS (ITU-T G.107) computed from the measured network numbers.
    """
    from lab import apps as A
    flows = res.get("flows") or {}
    summary = res.setdefault("apps", {})
    dur = float(res.get("duration", sc.get("duration", 30)))
    engine = res.get("engine") or "unknown"
    src_tag = "measured" if engine == "mininet" else f"engine:{engine}"
    for i, a in enumerate(sc.get("apps") or []):
        if a.get("type") not in OPNET_TYPES:
            continue
        aid = a.get("id") or f"a{i + 1}"
        native = {x["id"]: x for x in expand_app(a, aid, dur)}
        parts = {k: f for k, f in flows.items() if k in native}
        times, per_sub = [], {}
        thr_sum, n_thr = 0.0, 0
        delays, jits, losses = [], [], []
        by_t: Dict[float, Dict[str, Dict[str, Any]]] = {}
        for k, f in parts.items():
            nx = native[k]
            sub, role = (nx.get("role") or "/").split("/", 1)
            if nx["type"] == "tcp" and nx.get("bytes"):
                dt = A._done_time(f, int(nx["bytes"]))
                st_ = float(f.get("start", nx["start"]))
                tt = round(dt - st_, 3) if dt is not None else None
                per_sub.setdefault(sub, []).append({"id": k, "role": role, "start": st_, "response_s": tt})
                if tt is not None:
                    times.append(tt)
            A._explicit_intervals(f.get("series") or [])
            for p in f.get("series") or []:
                by_t.setdefault(p.get("t_end", p["t"]), {})[k] = p
                if p.get("delay_ms") is not None:
                    delays.append(p["delay_ms"])
                if p.get("jitter_ms") is not None:
                    jits.append(p["jitter_ms"])
                if p.get("loss_pct") is not None and nx["type"] == "udp":
                    losses.append(p["loss_pct"])
        series = [{"t": tt, "thr_bps": sum(p.get("thr_bps") or 0 for p in pts.values())} for tt, pts in sorted(by_t.items())]
        if series:
            thr_sum, n_thr = sum(p["thr_bps"] for p in series), len(series)
        avg = lambda xs, nd=3: round(sum(xs) / len(xs), nd) if xs else None  # noqa: E731
        sm: Dict[str, Any] = {"source": src_tag, "transfers": sum(1 for x in native.values() if x["type"] == "tcp" and x.get("bytes")),
                              "transfers_done": len(times), "avg_response_s": avg(times), "max_response_s": max(times) if times else None,
                              "avg_thr_bps": round(thr_sum / n_thr) if n_thr else 0, "avg_delay_ms": avg(delays),
                              "avg_jitter_ms": avg(jits), "loss_pct": avg(losses, 2)}
        if a["type"] in ("profile",) or per_sub:
            sm["per_application"] = {sub: {"transfers": len(v), "done": sum(1 for x in v if x["response_s"] is not None),
                                           "avg_response_s": avg([x["response_s"] for x in v if x["response_s"] is not None])}
                                     for sub, v in per_sub.items()}
        voices = []
        if a["type"] == "profile":
            specs = {_sub_name(ap, j): resolve(ap) for j, ap in enumerate(a.get("applications") or [])}
        else:
            specs = {a["type"]: resolve(a)}
        for sub, rs in specs.items():
            if rs.get("type") != "voice":
                continue
            ups = [f for k, f in parts.items() if (native[k].get("role") or "").startswith(sub + "/")]
            if not ups:
                continue
            d_ = [p["delay_ms"] for f in ups for p in f.get("series") or [] if p.get("delay_ms") is not None]
            j_ = [p["jitter_ms"] for f in ups for p in f.get("series") or [] if p.get("jitter_ms") is not None]
            l_ = [p["loss_pct"] for f in ups for p in f.get("series") or [] if p.get("loss_pct") is not None]
            ev = g107.evaluate(avg(d_), avg(j_) or 0.0, avg(l_, 2) or 0.0, rs.get("codec"), rs.get("frames_per_packet"))
            if ev:
                voices.append({"application": sub, **ev})
        if voices:
            sm["voice"] = voices
            sm["mos"] = min(v["mos"] for v in voices)
            sm["r_factor"] = min(v["r_factor"] for v in voices)
            sm["mos_source"] = g107.SOURCE
        if a["type"] == "vconf":
            sm["note"] = "no standard MOS for conferencing video here; reporting measured loss/delay/jitter only"
        if a["type"] in ("demand", "background"):
            from lab.model import parse_rate
            offered = sum(parse_rate(x["rate"]) for x in native.values())
            sm["offered_bps_sum_of_segments"] = round(offered)
        sla = _sla_check(a.get("sla"), sm)
        if sla:
            sm["sla"] = sla
        base = {"id": aid, "type": a["type"], "src": a.get("src"), "dst": a.get("dst"), "label": a.get("label") or f"{a['type']} {aid}",
                "parts": sorted(parts), "series": series, "summary": sm, "items": [x for v in per_sub.values() for x in v]}
        flows[aid] = base
        summary[aid] = {"type": a["type"], **sm}
    for f in flows.values():
        if f.get("group"):
            f["hidden"] = True
    return res
