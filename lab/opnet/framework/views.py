"""Scenario matrix (OPNET Scenario Manager) and effective-config view. Pure functions over dicts."""

import copy

from lab.experiment_comparison import design_diff

SCENARIO_DEFAULTS = {"duration": 30, "sample": 1, "ip_version": 4, "convergence_quiet_s": 1.0}


def scenario_matrix(project, runs=(), engine=None):
    """One row per scenario: size, failure/probe usage, and the newest run (optionally per engine).

    `runs` = run summary dicts as returned by RunManager.list (run_id, scenario_name, engine, status,
    created, wall_s). Newest = highest `created`."""
    rows = []
    newest = {}
    for r in runs or []:
        if engine and r.get("engine") != engine:
            continue
        key = r.get("scenario_name")
        if key not in newest or (r.get("created") or 0) > (newest[key].get("created") or 0):
            newest[key] = r
    for name, sc in sorted((project.get("scenarios") or {}).items()):
        sc = sc if isinstance(sc, dict) else {}
        last = newest.get(name)
        rows.append({
            "scenario": name, "duration": sc.get("duration", SCENARIO_DEFAULTS["duration"]),
            "apps": len(sc.get("apps") or []), "events": len(sc.get("events") or []),
            "failures": bool(sc.get("failures") or sc.get("failure_schedule") or sc.get("failure_schedules")),
            "probes": len(sc.get("probes") or []),
            "last_run": ({k: last.get(k) for k in ("run_id", "status", "engine", "created", "wall_s")} if last else None),
            "runs": sum(1 for r in runs or [] if r.get("scenario_name") == name),
        })
    return {"project": project.get("name"), "engine": engine, "scenarios": rows}


def duplicate_scenario(project, name, new_name):
    scs = project.get("scenarios") or {}
    if name not in scs:
        raise ValueError(f"scenario {name!r} not found")
    if not isinstance(new_name, str) or not new_name.strip() or new_name in scs:
        raise ValueError(f"new scenario name {new_name!r} is empty or already exists")
    out = copy.deepcopy(project)
    out["scenarios"][new_name] = copy.deepcopy(scs[name])
    return out


def effective_config(project, scenario_name):
    """What the engines will actually execute: schedules/failures expanded to events, applications
    expanded to flows, defaults filled in. `diff` lists JSON-pointer changes from the user's text."""
    from lab import apps as appmodels
    from lab import failures as failmodel
    from lab.opnet.framework.seeds import seed_record
    user = (project.get("scenarios") or {}).get(scenario_name)
    if not isinstance(user, dict):
        raise ValueError(f"scenario {scenario_name!r} not found")
    eff = appmodels.expand(failmodel.expand(project, user))
    defaults = {k: v for k, v in SCENARIO_DEFAULTS.items() if k not in user}
    return {"scenario": scenario_name, "user": user, "effective": eff, "defaults_applied": defaults,
            "diff": design_diff(user, eff, 200), "seeds": seed_record(user, None),
            "counts": {"apps": len(user.get("apps") or []), "effective_apps": len(eff.get("apps") or []),
                       "events": len(user.get("events") or []), "effective_events": len(eff.get("events") or [])}}
