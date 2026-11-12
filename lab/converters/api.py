"""FastAPI router for topology conversions (Containerlab, GraphML, Graphviz DOT, Cisco, CML/GNS3)."""

from __future__ import annotations

import json
from typing import Any, Dict, Optional
from fastapi import APIRouter, HTTPException, Request, Response
from fastapi.responses import JSONResponse
import yaml

from lab.converters.cisco_pkt import export_cisco_pkt, parse_cisco_pkt
from lab.converters.containerlab import export_containerlab, import_containerlab
from lab.converters.dot import export_graphviz_dot, import_graphviz_dot
from lab.converters.gns3_cml import export_cml_yaml, parse_cml_yaml
from lab.converters.graphml import export_graphml, import_graphml

converters_router = APIRouter(tags=["converters"])


async def _extract_request_payload(request: Request) -> bytes | str | dict:
    """Extract payload from request whether sent as raw body, JSON wrapper, or multipart/form-data."""
    content_type = request.headers.get("content-type", "").lower()
    if "multipart/form-data" in content_type:
        try:
            form = await request.form()
            for field_name in ("file", "upload", "content", "pkt", "yaml", "xml", "dot", "clab"):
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
            if isinstance(parsed, dict) and "xml" in parsed:
                return parsed["xml"]
            if isinstance(parsed, dict) and "dot" in parsed:
                return parsed["dot"]
            return parsed
        except Exception:
            pass

    return body


def _payload_to_str(payload: bytes | str | dict) -> str:
    """Convert payload to string."""
    if isinstance(payload, bytes):
        return payload.decode("utf-8", errors="replace")
    elif isinstance(payload, dict):
        return yaml.dump(payload)
    return str(payload)


# ─────────────────────────────────────────────────────────────────────────────
# Generic Format Endpoints: /api/convert/export/{format} and /api/convert/import/{format}
# ─────────────────────────────────────────────────────────────────────────────

@converters_router.post("/api/convert/export/{format}")
async def export_topology_endpoint(format: str, request: Request) -> Response:
    """Export NetLab project dictionary into Containerlab (.clab.yml), GraphML, Graphviz DOT, CML, or Cisco PKT."""
    try:
        body = await request.json()
    except Exception as exc:
        raise HTTPException(status_code=400, detail="Invalid JSON body.") from exc

    project = body.get("project") if isinstance(body, dict) and "project" in body else body
    if not isinstance(project, dict) or "devices" not in project:
        raise HTTPException(status_code=400, detail="Expected a valid NetLab project object with 'devices'.")

    fmt = format.lower().strip()
    name = project.get("name") or "netlab_topology"
    preview_mode = request.query_params.get("preview", "").lower() in ("true", "1") or (
        isinstance(body, dict) and bool(body.get("preview"))
    )

    try:
        if fmt in ("clab", "containerlab", "clab.yml", "clab.yaml"):
            content = export_containerlab(project)
            filename = f"{name}.clab.yml"
            media_type = "application/x-yaml"
        elif fmt in ("graphml", "xml", "yed", "gephi"):
            content = export_graphml(project)
            filename = f"{name}.graphml"
            media_type = "application/xml"
        elif fmt in ("dot", "graphviz", "gv"):
            content = export_graphviz_dot(project)
            filename = f"{name}.dot"
            media_type = "text/vnd.graphviz"
        elif fmt in ("cml", "gns3", "cml.yaml"):
            content = export_cml_yaml(project)
            filename = f"{name}.yaml"
            media_type = "application/x-yaml"
        elif fmt in ("cisco", "pkt", "packettracer"):
            content = export_cisco_pkt(project)
            filename = f"{name}.pkt"
            media_type = "application/xml"
        else:
            raise HTTPException(
                status_code=400,
                detail=f"Unsupported export format '{format}'. Supported formats: clab, graphml, dot, cml, cisco.",
            )

        if preview_mode:
            return JSONResponse({
                "format": fmt,
                "filename": filename,
                "content": content,
                "media_type": media_type,
            })

        return Response(
            content=content,
            media_type=media_type,
            headers={"Content-Disposition": f'attachment; filename="{filename}"'},
        )
    except HTTPException:
        raise
    except Exception as exc:
        raise HTTPException(status_code=400, detail=f"Failed to export topology to '{format}': {exc}") from exc


@converters_router.post("/api/convert/import/{format}")
async def import_topology_endpoint(format: str, request: Request) -> JSONResponse:
    """Import network topology from Containerlab (.clab.yml), GraphML, Graphviz DOT, CML, or Cisco PKT."""
    payload = await _extract_request_payload(request)
    if not payload:
        raise HTTPException(status_code=400, detail=f"Empty request body. Content is required for format '{format}'.")

    fmt = format.lower().strip()
    try:
        if fmt in ("clab", "containerlab", "clab.yml", "clab.yaml"):
            yaml_text = _payload_to_str(payload)
            project = import_containerlab(yaml_text)
        elif fmt in ("graphml", "xml", "yed", "gephi"):
            xml_text = _payload_to_str(payload)
            project = import_graphml(xml_text)
        elif fmt in ("dot", "graphviz", "gv"):
            dot_text = _payload_to_str(payload)
            project = import_graphviz_dot(dot_text)
        elif fmt in ("cml", "gns3", "cml.yaml"):
            yaml_text = _payload_to_str(payload)
            project = parse_cml_yaml(yaml_text)
        elif fmt in ("cisco", "pkt", "packettracer"):
            project = parse_cisco_pkt(payload)
        else:
            raise HTTPException(
                status_code=400,
                detail=f"Unsupported import format '{format}'. Supported formats: clab, graphml, dot, cml, cisco.",
            )

        return JSONResponse(project)
    except HTTPException:
        raise
    except Exception as exc:
        raise HTTPException(status_code=400, detail=f"Failed to import topology from '{format}': {exc}") from exc


# ─────────────────────────────────────────────────────────────────────────────
# Existing direct endpoints kept for backward compatibility
# ─────────────────────────────────────────────────────────────────────────────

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

    yaml_text = _payload_to_str(payload)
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
