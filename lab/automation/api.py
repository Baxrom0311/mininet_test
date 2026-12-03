"""FastAPI router for NetDevOps automation blueprints (pyATS testbed, Ansible, Terraform)."""

from __future__ import annotations

import json
import os
import re
from typing import Any, Dict, Optional
from fastapi import APIRouter, Body, Depends, HTTPException, Request, Response
from fastapi.responses import JSONResponse
from pydantic import BaseModel, ConfigDict, Field
import yaml

from lab.automation.pyats_exporter import export_pyats_testbed
from lab.model import empty_project
from lab.web_security import require_mutation_auth

automation_router = APIRouter(tags=["automation"])

LAB_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PROJECTS_DIR = os.path.join(LAB_DIR, "projects")
EXAMPLES_DIR = os.path.join(LAB_DIR, "examples")
MAX_BODY_BYTES = 10 * 1024 * 1024


class PyatsTestbedBody(BaseModel):
    model_config = ConfigDict(extra="allow")

    name: Optional[str] = Field(None, min_length=1, max_length=128)
    project: Optional[Dict[str, Any]] = None
    devices: Optional[Dict[str, Any]] = None
    links: Optional[Dict[str, Any]] = None


def _safe_filename(raw: Any, default: str = "netlab") -> str:
    name = os.path.basename(str(raw or "").strip())
    name = re.sub(r"[^A-Za-z0-9._-]+", "_", name).strip("._-")
    return name[:100] or default


def _resolve_project(app_state: Any, name: Optional[str] = None) -> Dict[str, Any]:
    """Resolves project dict from name, active running driver, or empty fallback.
    Sanitizes the project name and enforces symlink/containment checks.
    """
    if name:
        if not re.fullmatch(r"[A-Za-z0-9_-]{1,64}", name):
            raise HTTPException(status_code=400, detail=f"Invalid project name: {name}")
        for folder in (PROJECTS_DIR, EXAMPLES_DIR):
            base_resolved = os.path.realpath(folder)
            raw_path = os.path.join(base_resolved, f"{name}.json")
            if os.path.islink(raw_path):
                raise HTTPException(status_code=400, detail=f"Symlink project path denied: {name}")
            resolved = os.path.realpath(raw_path)
            try:
                inside = os.path.commonpath([base_resolved, resolved]) == base_resolved and resolved != base_resolved
            except ValueError:
                inside = False
            if not inside:
                raise HTTPException(status_code=400, detail=f"Invalid project path: {name}")
            if os.path.exists(resolved):
                with open(resolved, "r", encoding="utf-8") as f:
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

    proj_name = _safe_filename(project.get("name") or name or "netlab", "netlab")
    filename = f"{proj_name}_testbed.yaml"
    return Response(
        content=testbed_yaml,
        media_type="application/x-yaml; charset=utf-8",
        headers={"Content-Disposition": f'attachment; filename="{filename}"'},
    )


@automation_router.post("/api/automation/pyats/testbed", dependencies=[Depends(require_mutation_auth)])
async def post_pyats_testbed(
    request: Request,
    body: PyatsTestbedBody = Body(...),
    server_url: Optional[str] = None,
    format: Optional[str] = "yaml",
) -> Response:
    """Generates pyATS testbed YAML from an inline project payload."""
    raw_cl = request.headers.get("content-length")
    if raw_cl is not None:
        try:
            if int(raw_cl) > MAX_BODY_BYTES:
                raise HTTPException(status_code=413, detail="Request body too large")
        except ValueError as exc:
            raise HTTPException(status_code=400, detail="Invalid Content-Length") from exc

    payload = body.model_dump(exclude_unset=True)
    project = body.project if body.project is not None else payload
    if not isinstance(project, dict):
        raise HTTPException(status_code=400, detail="Invalid project JSON payload")

    resolved_url = _resolve_server_url(request, server_url)
    testbed_yaml = export_pyats_testbed(project, server_url=resolved_url)

    if (format or "").lower() == "json":
        parsed = yaml.safe_load(testbed_yaml)
        return JSONResponse(parsed)

    proj_name = _safe_filename(project.get("name") or "netlab", "netlab")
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
