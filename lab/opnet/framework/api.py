"""HTTP routes of the OPNET framework slice. server.py calls register(app) once (before static mounts)."""

from typing import Any, Dict

from fastapi import Body, HTTPException


def _bad(error):
    return HTTPException(400, str(error))


def register(app):
    from lab.opnet import stats
    from lab.opnet.framework import views
    from lab.opnet.framework.diff import diff_projects
    from lab.opnet.framework.lint import lint
    from lab.opnet.framework.trace import first_divergence

    def project_of(body, key="project"):
        p = body.get(key)
        if not isinstance(p, dict):
            raise HTTPException(400, f"{key}: project object required")
        return p

    @app.get("/api/telemetry/statistics")
    def statistics_registry():
        return {"statistics": [s.to_dict() for s in stats.all_stats()]}

    @app.post("/api/opnet/diff")
    def opnet_diff(body: Dict[str, Any] = Body(...)):
        a, b = project_of(body, "a"), project_of(body, "b")
        sa, sb = body.get("scenario_a"), body.get("scenario_b")
        if isinstance(sa, str):
            sa = (a.get("scenarios") or {}).get(sa)
        if isinstance(sb, str):
            sb = (b.get("scenarios") or {}).get(sb)
        return diff_projects(a, b, sa, sb, include_layout=bool(body.get("include_layout")))

    @app.post("/api/opnet/lint")
    def opnet_lint(body: Dict[str, Any] = Body(...)):
        project = project_of(body)
        sc = body.get("scenario")
        if isinstance(sc, str):
            sc = (project.get("scenarios") or {}).get(sc)
        return lint(project, sc)

    @app.post("/api/opnet/effective-config")
    def opnet_effective(body: Dict[str, Any] = Body(...)):
        try:
            return views.effective_config(project_of(body), body.get("scenario"))
        except ValueError as e:
            raise _bad(e)

    @app.post("/api/opnet/matrix")
    def opnet_matrix(body: Dict[str, Any] = Body(...)):
        project = project_of(body)
        runs = []
        name = project.get("name")
        mgr = getattr(app.state, "runs", None)
        if mgr is not None and isinstance(name, str):
            try:
                runs = mgr.list(name)
            except (ValueError, OSError):
                runs = []
        return views.scenario_matrix(project, runs, body.get("engine"))

    @app.post("/api/opnet/matrix/duplicate")
    def opnet_duplicate(body: Dict[str, Any] = Body(...)):
        try:
            return views.duplicate_scenario(project_of(body), body.get("scenario"), body.get("new_name"))
        except ValueError as e:
            raise _bad(e)

    @app.post("/api/opnet/trace/diff")
    def opnet_trace_diff(body: Dict[str, Any] = Body(...)):
        a, b = body.get("a"), body.get("b")
        if not isinstance(a, dict) or not isinstance(b, dict):
            raise HTTPException(400, "a and b: run result objects required")
        tol = body.get("tol_t", 0)
        if not isinstance(tol, (int, float)) or tol < 0:
            raise HTTPException(400, "tol_t: number >= 0")
        d = first_divergence(a, b, tol)
        return {"identical": d is None, "first_divergence": d}
