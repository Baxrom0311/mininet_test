"""Probes: choose which statistics a run keeps and how they are collected (OPNET probe objects).

Scenario field `probes` (absent or empty = keep everything, the default behaviour):

    "probes": [{"stat": "Link.Utilization",      # registry id or result_key ("links.util")
                "object": "l4",                  # link/flow/device id, or "*" (default)
                "start_s": 5, "stop_s": 25,      # optional window (stop exclusive)
                "mode": "bucket", "width": 5, "fn": "avg"}]   # all_values (default) | sample | bucket

apply_probes(run, scenario) filters the vector sections (flows[*].series, links, nodes) of a
finished run: only probed (object, statistic) pairs stay, reduced by the probe's mode. Flow
`summary` blocks, convergence, availability and events are NOT probe-able and stay as measured;
the applied probes are recorded in run["probes"].
"""

from lab.opnet.framework.collect import MODES, BUCKET_FUNCS, collect
from lab.opnet.stats import by_result_key, get

_SECTIONS = ("flows", "links", "nodes")


def _resolve(name):
    stat = get(name) if isinstance(name, str) else None
    if stat is None and isinstance(name, str):
        stat = by_result_key(name)
    return stat


def validate_probes(scenario):
    errs = []
    probes = (scenario or {}).get("probes")
    if probes in (None, []):
        return errs
    if not isinstance(probes, list):
        return ["probes: list required"]
    for i, p in enumerate(probes):
        if not isinstance(p, dict):
            errs.append(f"probes[{i}]: object required")
            continue
        stat = _resolve(p.get("stat"))
        if stat is None or not (stat.result_key or "").split(".")[0] in _SECTIONS:
            errs.append(f"probes[{i}].stat: unknown or not a per-object series ({p.get('stat')!r})")
        mode = p.get("mode", "all_values")
        if mode not in MODES:
            errs.append(f"probes[{i}].mode: one of {', '.join(MODES)}")
        elif mode == "bucket" and (not isinstance(p.get("width"), (int, float)) or p["width"] <= 0
                                   or p.get("fn", "sum") not in BUCKET_FUNCS):
            errs.append(f"probes[{i}]: bucket needs width > 0 and fn in {', '.join(BUCKET_FUNCS)}")
        elif mode == "sample" and not (p.get("every") or p.get("count")):
            errs.append(f"probes[{i}]: sample needs every (s) or count")
        for k in ("start_s", "stop_s"):
            if p.get(k) is not None and not isinstance(p[k], (int, float)):
                errs.append(f"probes[{i}].{k}: number required")
    return errs


def _points(item, section):
    return item.get("series") if section == "flows" and isinstance(item, dict) else item


def apply_probes(run, scenario):
    probes = (scenario or {}).get("probes")
    if not probes or not isinstance(run, dict) or validate_probes(scenario):
        return run
    wanted = {}        # (section, object) -> {field: probe}
    for p in probes:
        stat = _resolve(p["stat"])
        section, field = stat.result_key.split(".", 1)
        wanted.setdefault((section, p.get("object", "*")), {})[field] = p
    for section in _SECTIONS:
        data = run.get(section)
        if not isinstance(data, dict):
            continue
        for obj in list(data):
            fields = {**wanted.get((section, "*"), {}), **wanted.get((section, obj), {})}
            pts = _points(data[obj], section)
            if not fields:
                if any(s == section for s, _ in wanted):
                    del data[obj]                   # other objects of a probed section are dropped
                continue
            merged = {}
            for field, p in fields.items():
                kw = {k: p[k] for k in ("every", "count", "width", "fn") if k in p}
                vec = collect([(pt.get("t"), pt.get(field)) for pt in pts or [] if isinstance(pt, dict)],
                              p.get("mode", "all_values"), start=p.get("start_s"), stop=p.get("stop_s"), **kw)
                for t, v in vec:
                    merged.setdefault(t, {"t": t})[field] = v
            out = [merged[t] for t in sorted(merged)]
            if section == "flows":
                data[obj]["series"] = out
            else:
                data[obj] = out
    run["probes"] = probes
    return run
