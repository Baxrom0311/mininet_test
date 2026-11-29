"""FastAPI router for NetDevOps automation blueprints (pyATS testbed, Ansible, Terraform)."""

from __future__ import annotations

import json
import os
from typing import Any, Dict, Optional
from fastapi import APIRouter, Body, HTTPException, Request, Response
from fastapi.responses import JSONResponse
import yaml

from lab.automation.pyats_exporter import export_pyats_testbed
from lab.model import empty_project

automation_router = APIRouter(tags=["automation"])

LAB_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PROJECTS_DIR = os.path.join(LAB_DIR, "projects")
EXAMPLES_DIR = os.path.join(LAB_DIR, "examples")


def _resolve_project(app_state: Any, name: Optional[str] = None) -> Dict[str, Any]:
    """Resolves project dict from name, active running driver, or empty fallback.
    Sanitizes the project name to prevent path traversal.
    """
    if name:
        import re
        if not re.fullmatch(r"[A-Za-z0-9_-]+", name):
            raise HTTPException(status_code=400, detail=f"Invalid project name: {name}")
        for folder in (PROJECTS_DIR, EXAMPLES_DIR):
            path = os.path.join(folder, f"{name}.json")
            if os.path.exists(path):
                with open(path, "r", encoding="utf-8") as f:
                    return json.load(f)
        raise HTTPException(status_code=404, detail=f"Project '{name}' not found")

    driver = getattr(app_state, "driver", None) if app_state else None
    if driver and getattr(driver, "project", None) and isinstance(driver.project, dict):
        return driver.project

    return empty_project("untitled")


def _resolve_server_url(request: Request, server_url: Optional[str] = None) -> str:
    """Resolves server_url from explicit parameter or incoming request base URL."""
    if server_url and server_url.strip():
        return server_url.strip()
    try:
        base = str(request.base_url).rstrip("/")
        if base:
            return base
    except Exception:
        pass
    return "http://127.0.0.1:8000"


@automation_router.get("/api/automation/pyats/testbed")
async def get_pyats_testbed(
    request: Request,
    name: Optional[str] = None,
    server_url: Optional[str] = None,
    format: Optional[str] = "yaml",
) -> Response:
    """Generates and returns Cisco pyATS / Genie testbed YAML for a NetLab project."""
    app_state = getattr(request.app, "state", None) if hasattr(request, "app") else None
    project = _resolve_project(app_state, name=name)
    resolved_url = _resolve_server_url(request, server_url)

    testbed_yaml = export_pyats_testbed(project, server_url=resolved_url)

    if (format or "").lower() == "json":
        parsed = yaml.safe_load(testbed_yaml)
        return JSONResponse(parsed)

    proj_name = project.get("name") or name or "netlab"
    filename = f"{proj_name}_testbed.yaml"
    return Response(
        content=testbed_yaml,
        media_type="application/x-yaml; charset=utf-8",
        headers={"Content-Disposition": f'attachment; filename="{filename}"'},
    )


@automation_router.post("/api/automation/pyats/testbed")
async def post_pyats_testbed(
    request: Request,
    body: Dict[str, Any] = Body(...),
    server_url: Optional[str] = None,
    format: Optional[str] = "yaml",
) -> Response:
    """Generates pyATS testbed YAML from an inline project payload."""
    project = body.get("project") if isinstance(body, dict) and "project" in body and isinstance(body["project"], dict) else body
    if not isinstance(project, dict):
        raise HTTPException(status_code=400, detail="Invalid project JSON payload")

    resolved_url = _resolve_server_url(request, server_url)
    testbed_yaml = export_pyats_testbed(project, server_url=resolved_url)

    if (format or "").lower() == "json":
        parsed = yaml.safe_load(testbed_yaml)
        return JSONResponse(parsed)

    proj_name = project.get("name") or "netlab"
    filename = f"{proj_name}_testbed.yaml"
    return Response(
        content=testbed_yaml,
        media_type="application/x-yaml; charset=utf-8",
        headers={"Content-Disposition": f'attachment; filename="{filename}"'},
    )


@automation_router.get("/api/projects/{name}/export/pyats.yaml")
@automation_router.get("/api/projects/{name}/export/pyats.yml")
async def export_project_pyats_yaml(name: str, request: Request, server_url: Optional[str] = None) -> Response:
    """Exports a named project directly as pyATS testbed YAML file."""
    return await get_pyats_testbed(request=request, name=name, server_url=server_url, format="yaml")
