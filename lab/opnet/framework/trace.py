"""Ordered event trace + first-divergence diff (OPNET `etrace_diff` idea).

build_trace(run) merges topology/failure `events` and `route_events` into one ordered list with a
per-entry hash; first_divergence(a, b) reports the first index where two runs differ. Emulation
runs are not bit-deterministic: use `tol_t` (seconds) there; analytic/ns-3 can use tol_t=0.
"""

import hashlib
import json


def _entry(kind, t, body):
    text = json.dumps(body, sort_keys=True, separators=(",", ":"), default=str)
    return {"kind": kind, "t": float(t or 0), "body": body, "h": hashlib.sha256(text.encode()).hexdigest()[:16]}


def build_trace(run):
    items = []
    for e in run.get("events") or []:
        body = {k: e.get(k) for k in ("action", "link", "device", "source") if e.get(k) is not None}
        items.append(_entry("event", e.get("t"), body))
    for r in run.get("route_events") or []:
        items.append(_entry("route", r.get("t"), {"dev": r.get("dev"), "added": r.get("added") or [],
                                                  "removed": r.get("removed") or []}))
    return sorted(items, key=lambda x: (x["t"], x["kind"], x["h"]))


def trace_digest(run):
    h = hashlib.sha256()
    for item in build_trace(run):
        h.update(f"{item['t']:.6f}|{item['kind']}|{item['h']}\n".encode())
    return h.hexdigest()


def first_divergence(a, b, tol_t=0.0):
    """-> None when equal, else {"index", "a": entry|None, "b": entry|None}. Entries are equal when
    kind and body hash match and |t_a - t_b| <= tol_t."""
    ta, tb = build_trace(a), build_trace(b)
    for i in range(max(len(ta), len(tb))):
        x = ta[i] if i < len(ta) else None
        y = tb[i] if i < len(tb) else None
        if x is None or y is None or x["kind"] != y["kind"] or x["h"] != y["h"] or abs(x["t"] - y["t"]) > tol_t + 1e-12:
            return {"index": i, "a": x, "b": y}
    return None
