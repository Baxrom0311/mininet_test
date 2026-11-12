"""FastAPI router for topology conversions (Cisco Packet Tracer, CML, GNS3)."""

from __future__ import annotations

import json
from typing import Any, Dict, Optional
from fastapi import APIRouter, HTTPException, Request, Response
from fastapi.responses import JSONResponse
import yaml

from lab.converters.cisco_pkt import export_cisco_pkt, parse_cisco_pkt
from lab.converters.gns3_cml import export_cml_yaml, parse_cml_yaml

converters_router = APIRouter(tags=["converters"])


async def _extract_request_payload(request: Request) -> bytes | str | dict:
    """Extract payload from request whether sent as raw body, JSON wrapper, or multipart/form-data."""
    content_type = request.headers.get("content-type", "").lower()
    if "multipart/form-data" in content_type:
        try:
            form = await request.form()
            for field_name in ("file", "upload", "content", "pkt", "yaml"):
                if field_name in form:
                    upload = form[field_name]
                    if hasattr(upload, "read"):
                        return await upload.read()
                    elif isinstance(upload, str):
                        return upload
        except Exception:
            pass

    body = await request.body()
    if not body:
        return ""

    # Fallback multipart extractor if python-multipart is not installed
    if "multipart/form-data" in content_type and (body.startswith(b"--") or b"\r\n\r\n" in body):
        header_end = body.find(b"\r\n\r\n")
        if header_end != -1:
            data = body[header_end + 4 :]
            footer_idx = data.rfind(b"\r\n--")
            if footer_idx != -1:
                return data[:footer_idx]
            return data

    if "application/json" in content_type or body.strip().startswith(b"{"):
        try:
            parsed = json.loads(body.decode("utf-8", errors="replace"))
            if isinstance(parsed, dict) and "content" in parsed:
                return parsed["content"]
            if isinstance(parsed, dict) and "yaml" in parsed:
                return parsed["yaml"]
            return parsed
        except Exception:
            pass

    return body


@converters_router.post("/api/convert/import/cisco")
async def import_cisco_endpoint(request: Request) -> JSONResponse:
    """Import Cisco Packet Tracer (.pkt/.pka XML or JSON) topology and convert to NetLab project."""
    raw_content = await _extract_request_payload(request)
    if not raw_content:
        raise HTTPException(status_code=400, detail="Empty request body. Cisco Packet Tracer content is required.")

    try:
        project = parse_cisco_pkt(raw_content)
        return JSONResponse(project)
    except Exception as exc:
        raise HTTPException(status_code=400, detail=f"Failed to import Cisco Packet Tracer topology: {exc}") from exc


@converters_router.post("/api/convert/import/cml")
async def import_cml_endpoint(request: Request) -> JSONResponse:
    """Import Cisco Modeling Labs (CML) / GNS3 YAML topology and convert to NetLab project."""
    payload = await _extract_request_payload(request)
    if not payload:
        raise HTTPException(status_code=400, detail="Empty request body. CML/GNS3 YAML content is required.")

    if isinstance(payload, bytes):
        yaml_text = payload.decode("utf-8", errors="replace")
    elif isinstance(payload, dict):
        yaml_text = yaml.dump(payload)
    else:
        yaml_text = str(payload)

    if not yaml_text.strip():
        raise HTTPException(status_code=400, detail="Missing or empty YAML content.")

    try:
        project = parse_cml_yaml(yaml_text)
        return JSONResponse(project)
    except Exception as exc:
        raise HTTPException(status_code=400, detail=f"Failed to import CML/GNS3 YAML topology: {exc}") from exc


@converters_router.post("/api/convert/export/cml")
async def export_cml_endpoint(request: Request) -> Response:
    """Export NetLab project dictionary into CML/GNS3 YAML file."""
    try:
        body = await request.json()
    except Exception as exc:
        raise HTTPException(status_code=400, detail="Invalid JSON body.") from exc

    project = body.get("project") if isinstance(body, dict) and "project" in body else body
    if not isinstance(project, dict) or "devices" not in project:
        raise HTTPException(status_code=400, detail="Expected a valid NetLab project object with 'devices'.")

    try:
        yaml_out = export_cml_yaml(project)
        name = project.get("name") or "cml_topology"
        filename = f"{name}.yaml"
        return Response(
            content=yaml_out,
            media_type="application/x-yaml",
            headers={"Content-Disposition": f'attachment; filename="{filename}"'},
        )
    except Exception as exc:
        raise HTTPException(status_code=400, detail=f"Failed to export to CML YAML: {exc}") from exc


@converters_router.post("/api/convert/export/cisco")
async def export_cisco_endpoint(request: Request) -> Response:
    """Export NetLab project dictionary into Cisco Packet Tracer XML file."""
    try:
        body = await request.json()
    except Exception as exc:
        raise HTTPException(status_code=400, detail="Invalid JSON body.") from exc

    project = body.get("project") if isinstance(body, dict) and "project" in body else body
    if not isinstance(project, dict) or "devices" not in project:
        raise HTTPException(status_code=400, detail="Expected a valid NetLab project object with 'devices'.")

    try:
        xml_out = export_cisco_pkt(project)
        name = project.get("name") or "packet_tracer_topology"
        filename = f"{name}.pkt"
        return Response(
            content=xml_out,
            media_type="application/xml",
            headers={"Content-Disposition": f'attachment; filename="{filename}"'},
        )
    except Exception as exc:
        raise HTTPException(status_code=400, detail=f"Failed to export to Cisco PKT: {exc}") from exc
