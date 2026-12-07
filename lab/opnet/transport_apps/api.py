"""REST helpers: catalog and dry-run previews (no network is touched)."""
from __future__ import annotations

from typing import Any, Dict, Optional

from fastapi import APIRouter, Depends, HTTPException
from pydantic import BaseModel, ConfigDict, Field

from lab.opnet.transport_apps import app_models, g107, tcp_config, tcp_stats
from lab.web_security import require_mutation_auth

transport_apps_router = APIRouter(prefix="/api/opnet/transport-apps", tags=["opnet-transport-apps"])


class VoiceEval(BaseModel):
    delay_ms: float = Field(..., ge=0, le=10000)
    jitter_ms: float = Field(0, ge=0, le=10000)
    loss_pct: float = Field(0, ge=0, le=100)
    codec: str = "g711"
    frames_per_packet: Optional[int] = Field(None, ge=1, le=20)


class Free(BaseModel):
    model_config = ConfigDict(extra="allow")


@transport_apps_router.get("/catalog")
def catalog() -> Dict[str, Any]:
    return {"application_types": list(app_models.OPNET_TYPES), "presets": app_models.PRESETS,
            "voice_codecs": g107.CODECS, "tcp": tcp_config.catalog(), "tcp_statistics": tcp_stats.catalog(),
            "operation_modes": list(app_models.OPERATION_MODES),
            "qoe": {"voice": {"source": g107.SOURCE, "model": g107.MODEL}}}


@transport_apps_router.post("/voice/evaluate", dependencies=[Depends(require_mutation_auth)])
def voice_evaluate(body: VoiceEval) -> Dict[str, Any]:
    try:
        return g107.evaluate(body.delay_ms, body.jitter_ms, body.loss_pct, body.codec, body.frames_per_packet) or {}
    except ValueError as e:
        raise HTTPException(400, str(e))


@transport_apps_router.post("/tcp/plan", dependencies=[Depends(require_mutation_auth)])
def tcp_plan(body: Free) -> Dict[str, Any]:
    try:
        return tcp_config.plan(body.model_dump()).to_dict()
    except ValueError as e:
        raise HTTPException(400, str(e))


@transport_apps_router.post("/expand", dependencies=[Depends(require_mutation_auth)])
def expand(body: Free) -> Dict[str, Any]:
    a = body.model_dump()
    dur = float(a.pop("duration", 30))
    errs = app_models.validate_spec(a, dur) if a.get("type") in app_models.OPNET_TYPES else ["type must be an OPNET type"]
    if errs:
        raise HTTPException(400, "; ".join(errs))
    return {"apps": app_models.expand_app(a, a.get("id") or "app", dur)}
