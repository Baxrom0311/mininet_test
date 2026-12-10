"""Scalar + vector result export (OPNET `op_cvov`-like) driven by the statistic registry.

summary.csv  : one row per (run, scope, object, statistic): n,min,max,first,last,mean,std (scalars)
vectors.csv  : one row per (run, scope, object, statistic, t): value                      (vectors)
"""

from lab.opnet.framework.collect import summarize
from lab.opnet.stats import by_result_key

SUMMARY_HEADER = ["run_id", "scope", "object", "statistic", "unit", "source", "n", "min", "max", "first", "last",
                  "mean", "std"]
VECTOR_HEADER = ["run_id", "scope", "object", "statistic", "unit", "t", "value"]
# result section -> (container accessor, registry scope)
_SECTIONS = (("flows", "flow"), ("links", "link"), ("nodes", "node"))


def _series(run):
    """Yield (scope, object, stat, [(t, v)]) for every registered series present in a run."""
    for section, scope in _SECTIONS:
        data = run.get(section) or {}
        if not isinstance(data, dict):
            continue
        for obj, item in data.items():
            pts = item.get("series") if section == "flows" and isinstance(item, dict) else item
            if not isinstance(pts, list):
                continue
            fields = []
            for p in pts:
                if isinstance(p, dict):
                    fields.extend(k for k in p if k != "t" and k not in fields)
            for field in fields:
                stat = by_result_key(f"{section}.{field}")
                if stat is None:
                    continue
                yield scope, obj, stat, [(p.get("t"), p.get(field)) for p in pts if isinstance(p, dict)]
    for index, c in enumerate(run.get("convergence") or []):
        obj = f"{c.get('action')}@{c.get('t')}:{c.get('link') or ''}"
        for field in ("converged_s", "first_change_s", "activity"):
            stat = by_result_key(f"convergence.{field}")
            if stat is not None and isinstance(c.get(field), (int, float)):
                yield "network", obj, stat, [(c.get("t"), c.get(field))]


def summary_rows(runs):
    for run in runs:
        rid = run.get("run_id") or ""
        for scope, obj, stat, pts in _series(run):
            s = summarize(v for _t, v in pts)
            if s is not None:
                yield [rid, scope, obj, stat.id, stat.unit, stat.source, s["n"], s["min"], s["max"], s["first"],
                       s["last"], s["mean"], s["std"]]


def vector_rows(runs):
    for run in runs:
        rid = run.get("run_id") or ""
        for scope, obj, stat, pts in _series(run):
            for t, v in pts:
                if v is not None:
                    yield [rid, scope, obj, stat.id, stat.unit, t, v]


def router_convergence_rows(runs):
    """convergence_routers.csv: per-router split of each convergence record."""
    for run in runs:
        rid = run.get("run_id") or ""
        for c in run.get("convergence") or []:
            for dev, r in sorted((c.get("per_router") or {}).items()):
                yield [rid, c.get("t"), c.get("action"), c.get("link"), dev, r.get("first_change_s"),
                       r.get("converged_s"), r.get("activity")]


ROUTER_CONVERGENCE_HEADER = ["run_id", "t", "action", "target", "device", "first_change_s", "converged_s",
                             "activity"]
