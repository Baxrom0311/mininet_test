"""OPNET statistic collection modes and scalar summaries.

OPNET probes pick a capture mode per statistic: "all values", "sample" (every N seconds or
every Nth value) or "bucket" (a window of N seconds reduced by sum / average / min / max /
count). This module applies the same reductions to a vector of (t, value) points.
"""

import math

MODES = ("all_values", "sample", "bucket")
BUCKET_FUNCS = ("sum", "avg", "min", "max", "count")


def _num(v):
    return isinstance(v, (int, float)) and not isinstance(v, bool) and math.isfinite(v)


def clean(points):
    """Keep finite numeric (t, v) pairs, sorted by t."""
    return sorted(((float(t), float(v)) for t, v in points if _num(t) and _num(v)), key=lambda p: p[0])


def collect(points, mode="all_values", *, every=None, count=None, width=None, fn="sum", start=None, stop=None):
    """Reduce [(t, v)] by capture mode. Returns [(t, v)].

    all_values: every point.            sample: value held at each k*`every` seconds (last point at/before it),
    or every `count`-th point.          bucket: points in [k*width, (k+1)*width) reduced by `fn`
    (sum|avg|min|max|count), stamped at the bucket END; empty buckets are skipped.
    start/stop (seconds, stop exclusive) restrict the probe window first."""
    if mode not in MODES:
        raise ValueError(f"mode must be one of {MODES}")
    pts = [p for p in clean(points) if (start is None or p[0] >= start) and (stop is None or p[0] < stop)]
    if mode == "all_values":
        return pts
    if mode == "sample":
        if count:
            n = int(count)
            if n < 1:
                raise ValueError("sample count must be >= 1")
            return pts[n - 1::n]
        if not every or float(every) <= 0:
            raise ValueError("sample needs every > 0 (seconds) or count >= 1")
        every = float(every)
        out, i, held, k = [], 0, None, 1
        while pts and k * every <= pts[-1][0] + 1e-9:      # zero-order hold at grid times
            while i < len(pts) and pts[i][0] <= k * every + 1e-9:
                held = pts[i][1]
                i += 1
            if held is not None:
                out.append((round(k * every, 9), held))
            k += 1
        return out
    if fn not in BUCKET_FUNCS:
        raise ValueError(f"bucket fn must be one of {BUCKET_FUNCS}")
    if not width or float(width) <= 0:
        raise ValueError("bucket needs width > 0 (seconds)")
    width = float(width)
    buckets = {}
    for t, v in pts:
        buckets.setdefault(int(math.floor(t / width + 1e-9)), []).append(v)
    red = {"sum": sum, "avg": lambda x: sum(x) / len(x), "min": min, "max": max, "count": len}[fn]
    return [(round((k + 1) * width, 9), red(vs)) for k, vs in sorted(buckets.items())]


def summarize(values):
    """Scalar summary like op_cvov columns: n, min, max, first, last, mean, std (sample, n-1)."""
    vals = [float(v) for v in values if _num(v)]
    if not vals:
        return None
    n = len(vals)
    mean = sum(vals) / n
    std = math.sqrt(sum((v - mean) ** 2 for v in vals) / (n - 1)) if n > 1 else 0.0
    return {"n": n, "min": min(vals), "max": max(vals), "first": vals[0], "last": vals[-1], "mean": mean, "std": std}
