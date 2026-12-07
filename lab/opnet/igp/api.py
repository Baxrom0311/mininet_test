"""REST router for the IGP slice (/api/opnet/igp/*)."""

from typing import Any, Dict

from fastapi import APIRouter, Body

from . import profiles
from .validate import SUPPORT, extra_config, validate_project

router = APIRouter(prefix="/api/opnet/igp", tags=["opnet-igp"])


@router.get("/profiles")
def get_profiles() -> Dict[str, Any]:
    return profiles.listing()


@router.get("/support")
def get_support() -> Dict[str, Any]:
    return SUPPORT


@router.post("/validate")
def post_validate(project: Dict[str, Any] = Body(...)) -> Dict[str, Any]:
    errors = validate_project(project)
    return {"ok": not errors, "errors": errors}


@router.post("/preview")
def post_preview(body: Dict[str, Any] = Body(...)) -> Dict[str, Any]:
    proto, name = body.get("protocol"), body.get("device")
    if proto not in SUPPORT or proto == "igrp":
        return {"ok": False, "error": f"unsupported protocol {proto!r}"}
    try:
        return {"ok": True, "config": extra_config(body.get("project"), name, proto)}
    except ValueError as exc:
        return {"ok": False, "error": str(exc)}
