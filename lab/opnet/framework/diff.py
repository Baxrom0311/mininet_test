"""Scenario/project difference report (OPNET "Network Difference Report" idea).

    diff_projects(a, b, scenario_a=None, scenario_b=None) ->
      {"identical", "devices": {added, removed, changed}, "links": {...}, "startup": {dev: [unified diff lines]},
       "scenario": {...design_diff...} | None, "changes": [bounded JSON-pointer diff]}

Canvas positions (x, y) are ignored unless include_layout=True; they are not configuration.
Reuses lab.experiment_comparison.design_diff for the JSON-pointer changes.
"""

import copy
import difflib

from lab.experiment_comparison import design_diff

LAYOUT_KEYS = ("x", "y", "geo")


def _strip(devices, include_layout):
    out = copy.deepcopy(devices or {})
    if not include_layout:
        for d in out.values():
            if isinstance(d, dict):
                for k in LAYOUT_KEYS:
                    d.pop(k, None)
    return out


def _section(a, b):
    a, b = a or {}, b or {}
    return {"added": sorted(set(b) - set(a)), "removed": sorted(set(a) - set(b)),
            "changed": sorted(k for k in set(a) & set(b) if a[k] != b[k])}


def diff_projects(a, b, scenario_a=None, scenario_b=None, *, include_layout=False, limit=200):
    da, db = _strip(a.get("devices"), include_layout), _strip(b.get("devices"), include_layout)
    la, lb = a.get("links") or {}, b.get("links") or {}
    out = {"devices": _section(da, db), "links": _section(la, lb), "startup": {}, "scenario": None}
    for dev in out["devices"]["changed"]:
        sa = ((da[dev].get("config") or {}).get("startup") or "").splitlines()
        sb = ((db[dev].get("config") or {}).get("startup") or "").splitlines()
        if sa != sb:
            out["startup"][dev] = [ln for ln in difflib.unified_diff(sa, sb, "a", "b", lineterm="", n=0)]
    scenario_diff = None
    if scenario_a is not None or scenario_b is not None:
        scenario_diff = design_diff(scenario_a or {}, scenario_b or {}, limit)
        out["scenario"] = scenario_diff
    out["changes"] = design_diff({"devices": da, "links": la}, {"devices": db, "links": lb}, limit)["changes"]
    out["identical"] = (not out["changes"] and not (scenario_diff and scenario_diff["changes"]))
    return out
